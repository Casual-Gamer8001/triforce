/* Which renderer the rx_* calls go to (gpu/vk/vk_api.h): the WebGPU one in the executable (gpu/render, its
   functions renamed wgr_* by rx_wgpu_names.h) or, with RX_BACKEND=vulkan, the Vulkan one in mkw_vk.dll beside the
   executable. Decided at rx_start, before any other rx_* call; a DLL that is missing or finds no usable Vulkan
   device leaves the WebGPU renderer in place (logged). */
#include "hos.h"
#include "oot_title_movie.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <emmintrin.h>   /* ((Triforce, 12-03) collect_in_plan: SSE2, every x86-64 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "../gpu/vk/vk_api.h"
#include "../gpu/vk/dlss_math.h"

/* the WebGPU renderer (gpu/render, renamed) */
int wgr_start(void *hwnd);
void wgr_resize(int width, int height);
const char *wgr_describe(void);
void wgr_stats(int64_t *draws, int64_t *skipped, int64_t *pipelines);
void wgr_nvn_submit(const uint64_t *handles, int n);
uint64_t wgr_nvn_fence(void);
uint64_t wgr_nvn_pushed(void);
uint64_t wgr_nvn_replayed(void);
int wgr_nvn_wait(uint64_t fence, uint64_t timeout_ns);
void wgr_wait_writebacks_reading(const void *p, uint64_t n);
void wgr_nvn_finish(void);
void wgr_nvn_present(const nvn_tex *t, const int crop[4]);
void wgr_nvn_register_texture(int id, const nvn_tex *t, const nvn_view *v);
void wgr_nvn_register_sampler(int id, const nvn_samp_par *p);
void wgr_nvn_set_texture_pool_size(int n);
void wgr_nvn_texture_released(const nvn_tex *t);
void wgr_nvn_program_released(const nvn_prog *p);
void wgr_nvn_read_texels(const nvn_tex *t, unsigned level, unsigned layer0, const NVNcopyRegion *r, uint8_t *dst,
                         uint64_t row, uint64_t img);
void wgr_nvn_write_texels(const nvn_tex *t, unsigned level, unsigned layer0, const NVNcopyRegion *r,
                          const uint8_t *src, uint64_t row, uint64_t img);
void wgr_nvn_invalidate(uint64_t gpu, uint64_t size);

/* what the Vulkan back end is given */
uint8_t *hos_guest_base(void);
uint64_t hos_guest_size(void);
uint8_t *hos_gpu_ptr(uint64_t va, uint64_t *avail);
uint64_t nvn_gpu_guest(uint64_t gpu);
int nvn_gpu_read(uint64_t gpu, void *dst, uint64_t n);
int nvn_gpu_write(uint64_t gpu, const void *src, uint64_t n);
uint32_t *rx_collect_written(int64_t *count);   /* gpu/render/rx_core.cpp: the soft write watch's pages */
void nvn_tex_layout(const nvn_texdesc *d, nvn_texlayout *o);
uint64_t nvn_tex_level_offset(const nvn_texdesc *d, unsigned level);
int nvn_fmt_bpb(int format, int *bw, int *bh);
int nvn_depth_minus_w(void);
int hos_gpu_pools(uint64_t (*out)[2], int max);
uint32_t hos_gpu_maps_generation(void);
uint32_t nvn_vmap_generation(void);
uint64_t hos_reserved_cpus(void);   /* hos_thread.c */
uint64_t hos_nvn_call_lr(void);   /* ((Triforce, 12-03) nvn_native.c */
extern float hos_aspect_ratio;      /* hos_main.c: the guest camera aspect applied at startup, or 0 */
uint32_t hos_pad_raw(void);         /* nn_hid.c: the gamepads and the controls, for the Insert menu */
int hos_binding(int set, int button, int slot);
int hos_mic_count(void);            /* nn_audio_in.c: the microphones, for the Insert menu */
const char *hos_mic_name(int index);
void hos_mic_select(int mode, const char *name, int index);
int hos_mic_test(int enabled, int *levels);   /* ((Triforce) 20: the Test microphone row) */
int hos_prompts_live_parts(void);   /* ((Triforce) 23: prompts.c) */
int hos_netplay(int op, int field, char *text, int capacity);   /* ((Triforce) 33: netplay.c) */
int hos_oot_map_query(int op, char *text, int capacity);   /* ((Triforce) the N64 menu's Map page: oot_map.c) */
int hos_reset_binding(int button);   /* ((Triforce) 23: nn_hid.c, the Controls page's per-control reset) */
int hos_rebind_control(int set, int button, int slot, int code, uint64_t approved, uint64_t *conflicts);
int hos_binding_is_default(int button);
void hos_ui_world_set(int on);   /* ((Triforce) 26: hos_ui_tag.c, the world-space UI tag on or off) */
void hos_bind(int set, int button, int slot, int code);
int hos_prompts_face(void);         /* prompts.c */
int hos_prompts_pad_face(void);
#include "hos_screens.h"   /* ((Triforce) display.c: the connected screens, for the Insert menu's Output resolution) */
#if defined(A64_WRITE_TRACK) && !defined(__EMSCRIPTEN__)
void hos_mark_written(const void *p, size_t n);
#endif

static void host_log(const char *line) { hos_log("%s", line); }
#if defined(A64_WRITE_TRACK) && !defined(__EMSCRIPTEN__)
int hos_gpu_guest_ranges(uint64_t (*out)[2], int max);
/* The soft write watch's marks (rt/a64.h A64_MARK, hos_mark_written) over the GPU-visible ranges, read and cleared:
   the Vulkan back end's own collection (gpu/render's rx_collect_written works only with the WebGPU renderer started).
   One consumer: with Vulkan the WebGPU renderer never runs. */
#ifdef A64_MARK_ONE
/* A64_MARK_ONE (build.py RX_MARK_ONE=1): lifted code marks the page of a store's first byte alone, so a mark says "this
   page and the next may have been written" (a store is at most 4 KB long: rt/a64.h, the lift's mark groups). */
static int page_collected(uint64_t page) {   /* is the page in a range some collection reads (and so clears its mark)? */
    static uint64_t (*all)[2];
    static SRWLOCK mu = SRWLOCK_INIT;
    int in = 0;
    AcquireSRWLockExclusive(&mu);
    if (!all) all = malloc(sizeof *all * 4096);
    const int n = hos_gpu_guest_ranges(all, 4096);
    for (int i = 0; i < n && !in; i++) in = page >= all[i][0] >> 12 && page < (all[i][1] + 4095) >> 12;
    ReleaseSRWLockExclusive(&mu);
    return in;
}
#endif
#ifndef A64_MARK_ONE
/* RX_VK_COLLECT_FAST (default on; =0: the walk below): the same scan with unaligned loads at the ranges' edges. collect_in
   skips clean marks 32 or 8 at a time only from a page number aligned to that size, so each of the ~1,500 capture ranges (and
   ~760 the replay collects) began and ended with up to ~38 single-page atomic loads, twice a submit, six submits a frame.
   Here the blocks are read wherever the walk is (the marks are bytes: memcpy into words is an unaligned load), 256 pages a
   look, and only a non-zero byte of a non-zero block is exchanged. Same result: a page is taken when its mark reads non-zero
   and the exchange that clears it returns non-zero (acquire), in ascending page order within a range and in range order. A
   mark the game sets after the block was read is left for the next scan, as collect_in leaves a mark set after its own load
   of that byte. The block reads are plain loads of bytes others store atomically, as collect_in's skips always were (x86-64:
   a byte load is atomic) */
static int collect_fast_on(void) {
    static int v = -1;
    if (v < 0) {
        const char *e = getenv("RX_VK_COLLECT_FAST");
        v = !e || atoi(e) != 0;
    }
    return v;
}
static inline void collect_take(uint64_t p, uint32_t **out, size_t *n, size_t *cap) {
    if (__atomic_exchange_n(&a64_dirty[p], 0, __ATOMIC_ACQUIRE)) {
        if (*n == *cap) *out = realloc(*out, (*cap *= 2) * sizeof **out);
        (*out)[(*n)++] = (uint32_t)p;
    }
}
static int64_t collect_in_fast(const uint64_t (*ranges)[2], int nranges, uint32_t **pages) {
    size_t n = 0, cap = 4096;
    uint32_t *out = malloc(cap * sizeof *out);
    for (int r = 0; r < nranges; r++) {
        const uint64_t lo = ranges[r][0], hi = ranges[r][1] < hos_guest_size() ? ranges[r][1] : hos_guest_size();
        uint64_t p1 = (hi + 4095) >> 12;
        if (p1 > A64_DIRTY_PAGES) p1 = A64_DIRTY_PAGES;
        uint64_t p = lo >> 12;
        while (p < p1) {
            if (p + 256 <= p1) {
                uint64_t w[32], any = 0;
                memcpy(w, &a64_dirty[p], 256);
                for (int k = 0; k < 32; k++) any |= w[k];
                if (any)
                    for (int k = 0; k < 32; k++)
                        for (int b = 0; w[k] && b < 8; b++)
                            if ((w[k] >> (8 * b)) & 0xFF) collect_take(p + 8 * k + b, &out, &n, &cap);
                p += 256;
                continue;
            }
            if (p + 32 <= p1) {
                uint64_t w[4];
                memcpy(w, &a64_dirty[p], 32);
                if (w[0] | w[1] | w[2] | w[3])
                    for (int k = 0; k < 4; k++)
                        for (int b = 0; w[k] && b < 8; b++)
                            if ((w[k] >> (8 * b)) & 0xFF) collect_take(p + 8 * k + b, &out, &n, &cap);
                p += 32;
                continue;
            }
            if (p + 8 <= p1) {
                uint64_t w;
                memcpy(&w, &a64_dirty[p], 8);
                for (int b = 0; w && b < 8; b++)
                    if ((w >> (8 * b)) & 0xFF) collect_take(p + b, &out, &n, &cap);
                p += 8;
                continue;
            }
            if (__atomic_load_n(&a64_dirty[p], __ATOMIC_RELAXED)) collect_take(p, &out, &n, &cap);
            p++;
        }
    }
    *pages = out;
    return (int64_t)n;
}
/* ((Triforce, 12-03) RX_VK_COLLECT_PLAN (default on; =0: collect_in_fast above): the same marks taken by a plan made once
   for a list of ranges. A capture scans the same ~2,950 ranges (2.2 GB) at every submit, 7 a frame, most on the main
   thread, which is the game loop's critical path: 0.07 ms each, 0.5 ms a frame. Warm in the cache it cost the same: the
   time was the walk's branches at each range's ragged ends (~190 pages a range), not the reads. The plan is the 64-page
   lines the ranges reach (one 64-byte line of marks each), ascending, each with a mask of its pages in the ranges, kept per
   thread while the ranges are byte for byte the same (memcmp) and the guest size too; a line is four 16-byte loads ORed and
   one test, a mark taken only where the line has one and the mask allows it. Same pages and the table left the same
   (lab benchmark, 12-03: 62 -> 14 us warm, 90 -> 50 us with the table evicted); the pages come out in ascending order (the
   walk gave them in range order: the same for the sorted lists the callers pass). SSE2 only: the host may be x86-64-v2 */
static int collect_plan_on(void) {
    static int v = -1;
    if (v < 0) {
        const char *e = getenv("RX_VK_COLLECT_PLAN");
        v = !e || atoi(e) != 0;
    }
    return v;
}
typedef struct {
    uint64_t *ranges;   /* (the list the plan was made from, compared at each call) */
    int nranges, cap_ranges;
    uint64_t gsize;
    uint32_t *lines;    /* (line numbers: page >> 6, ascending, once each) */
    uint64_t *masks;    /* (a bit a page of the line: in the ranges) */
    size_t n, cap;
} CollectPlan;
static int plan_pair_cmp(const void *a, const void *b) {
    const uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : x > y;
}
static void collect_plan_build(CollectPlan *pl, const uint64_t (*ranges)[2], int nranges, uint64_t gsize) {
    size_t m = 0, cap = 1024;
    uint64_t *e = malloc(cap * 2 * sizeof *e);   /* (line, mask) pairs, sorted by line below and merged */
    for (int r = 0; r < nranges; r++) {
        const uint64_t hi = ranges[r][1] < gsize ? ranges[r][1] : gsize;
        uint64_t p = ranges[r][0] >> 12, p1 = (hi + 4095) >> 12;
        if (p1 > A64_DIRTY_PAGES) p1 = A64_DIRTY_PAGES;
        while (p < p1) {
            const uint64_t line = p >> 6, end = ((line + 1) << 6) < p1 ? (line + 1) << 6 : p1;
            const unsigned a = (unsigned)(p & 63), z = (unsigned)(end - (line << 6));   /* (the line's pages [a, z)) */
            const uint64_t mask = (z == 64 ? ~0ull : (1ull << z) - 1) & ~((1ull << a) - 1);
            if (m == cap) e = realloc(e, (cap *= 2) * 2 * sizeof *e);
            e[2 * m] = line, e[2 * m + 1] = mask, m++;
            p = end;
        }
    }
    int sorted = 1;   /* (the callers' lists come sorted: no sort then) */
    for (size_t i = 1; i < m && sorted; i++) sorted = e[2 * i] >= e[2 * i - 2];
    if (!sorted) qsort(e, m, 2 * sizeof *e, plan_pair_cmp);
    if (pl->cap < m) {
        pl->cap = m;
        pl->lines = realloc(pl->lines, m * sizeof *pl->lines), pl->masks = realloc(pl->masks, m * sizeof *pl->masks);
    }
    size_t n = 0;
    for (size_t i = 0; i < m; i++) {
        if (n && pl->lines[n - 1] == (uint32_t)e[2 * i]) pl->masks[n - 1] |= e[2 * i + 1];
        else pl->lines[n] = (uint32_t)e[2 * i], pl->masks[n] = e[2 * i + 1], n++;
    }
    pl->n = n;
    free(e);
    if (pl->cap_ranges < nranges) pl->cap_ranges = nranges, pl->ranges = realloc(pl->ranges, (size_t)nranges * sizeof *ranges);
    if (nranges) memcpy(pl->ranges, ranges, (size_t)nranges * sizeof *ranges);
    pl->nranges = nranges, pl->gsize = gsize;
}
static int collect_plan_same(const CollectPlan *pl, const uint64_t (*ranges)[2], int nranges, uint64_t gsize) {
    return pl->nranges == nranges && pl->gsize == gsize && pl->ranges && (!nranges || !memcmp(pl->ranges, ranges, (size_t)nranges * sizeof *ranges));
}
static int64_t collect_in_plan(const uint64_t (*ranges)[2], int nranges, uint32_t **pages) {
    /* (each collecting thread its own two: a thread that collects two lists (the captures' and the whole collection's)
       keeps both rather than making them again in turn) */
    static _Thread_local CollectPlan pls[2];
    static _Thread_local int last;
    const uint64_t gsize = hos_guest_size();
    int k = last;
    if (!collect_plan_same(&pls[k], ranges, nranges, gsize)) {
        k ^= 1;
        if (!collect_plan_same(&pls[k], ranges, nranges, gsize)) collect_plan_build(&pls[k], ranges, nranges, gsize);
    }
    last = k;
    const CollectPlan pl = pls[k];
    size_t n = 0, cap = 4096;
    uint32_t *out = malloc(cap * sizeof *out);
    const __m128i zero = _mm_setzero_si128();
    const uint8_t *const marks = a64_dirty;
    for (size_t i = 0; i < pl.n; i++) {
        const uint8_t *q = marks + ((uint64_t)pl.lines[i] << 6);
        if (i + 16 < pl.n) _mm_prefetch((const char *)(marks + ((uint64_t)pl.lines[i + 16] << 6)), _MM_HINT_T0);
        /* (plain loads of bytes the game stores atomically, as the walks' skips: x86-64 byte loads are atomic) */
        const __m128i a = _mm_loadu_si128((const __m128i *)q), b = _mm_loadu_si128((const __m128i *)(q + 16)),
                      c = _mm_loadu_si128((const __m128i *)(q + 32)), d = _mm_loadu_si128((const __m128i *)(q + 48));
        if (_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_or_si128(_mm_or_si128(a, b), _mm_or_si128(c, d)), zero)) == 0xFFFF) continue;
        uint64_t nz = ~((uint64_t)(uint16_t)_mm_movemask_epi8(_mm_cmpeq_epi8(a, zero)) |
                        (uint64_t)(uint16_t)_mm_movemask_epi8(_mm_cmpeq_epi8(b, zero)) << 16 |
                        (uint64_t)(uint16_t)_mm_movemask_epi8(_mm_cmpeq_epi8(c, zero)) << 32 |
                        (uint64_t)(uint16_t)_mm_movemask_epi8(_mm_cmpeq_epi8(d, zero)) << 48) & pl.masks[i];
        while (nz) {
            collect_take(((uint64_t)pl.lines[i] << 6) + (uint64_t)__builtin_ctzll(nz), &out, &n, &cap);
            nz &= nz - 1;
        }
    }
    *pages = out;
    return (int64_t)n;
}
#endif
static int64_t collect_in(const uint64_t (*ranges)[2], int nranges, uint32_t **pages) {
#ifndef A64_MARK_ONE
    if (collect_fast_on() && collect_plan_on()) return collect_in_plan(ranges, nranges, pages);
    if (collect_fast_on()) return collect_in_fast(ranges, nranges, pages);
#endif
    size_t n = 0, cap = 4096;
    uint32_t *out = malloc(cap * sizeof *out);
    for (int r = 0; r < nranges; r++) {
        const uint64_t lo = ranges[r][0], hi = ranges[r][1] < hos_guest_size() ? ranges[r][1] : hos_guest_size();
        uint64_t p1 = (hi + 4095) >> 12;
        if (p1 > A64_DIRTY_PAGES) p1 = A64_DIRTY_PAGES;
#ifdef A64_MARK_ONE
        /* carry: the page before was marked, so this one may be written too. Into the range's first page from the page
           before it: that mark is another collection's to clear, or nobody's (then it is cleared here: it would say so at
           every collection). Out of the range's last page: marked on for whoever collects the page after. */
        uint64_t p = lo >> 12;
        int carry = 0;
        if (p > 0 && p <= p1 && __atomic_load_n(&a64_dirty[p - 1], __ATOMIC_RELAXED)) {
            carry = 1;
            if (!page_collected(p - 1)) __atomic_exchange_n(&a64_dirty[p - 1], 0, __ATOMIC_ACQUIRE);
        }
        while (p < p1) {
            if (!carry) {
                if (!(p & 31) && p + 32 <= p1) {   /* (32 pages at a time while none is marked) */
                    uint64_t w[4];
                    memcpy(w, &a64_dirty[p], 32);
                    if (!(w[0] | w[1] | w[2] | w[3])) {
                        p += 32;
                        continue;
                    }
                }
                if (!(p & 7) && p + 8 <= p1) {   /* (eight pages a load while none is marked) */
                    uint64_t w;
                    memcpy(&w, &a64_dirty[p], 8);
                    if (!w) {
                        p += 8;
                        continue;
                    }
                }
            }
            const int marked = __atomic_load_n(&a64_dirty[p], __ATOMIC_RELAXED) && __atomic_exchange_n(&a64_dirty[p], 0, __ATOMIC_ACQUIRE);
            if (marked || carry) {
                if (n == cap) out = realloc(out, (cap *= 2) * sizeof *out);
                out[n++] = (uint32_t)p;
            }
            carry = marked;
            p++;
        }
        if (carry && p1 < A64_DIRTY_PAGES) __atomic_store_n(&a64_dirty[p1], 1, __ATOMIC_RELEASE);
        continue;
#endif
        for (uint64_t p = lo >> 12; p < p1;) {
            if (!(p & 31) && p + 32 <= p1) {   /* (32 pages at a time while none is marked) */
                uint64_t w[4];
                memcpy(w, &a64_dirty[p], 32);
                if (!(w[0] | w[1] | w[2] | w[3])) {
                    p += 32;
                    continue;
                }
            }
            if (!(p & 7) && p + 8 <= p1) {   /* (eight pages a load while none is marked) */
                uint64_t w;
                memcpy(&w, &a64_dirty[p], 8);
                if (!w) {
                    p += 8;
                    continue;
                }
            }
            if (__atomic_load_n(&a64_dirty[p], __ATOMIC_RELAXED) && __atomic_exchange_n(&a64_dirty[p], 0, __ATOMIC_ACQUIRE)) {
                if (n == cap) out = realloc(out, (cap *= 2) * sizeof *out);
                out[n++] = (uint32_t)p;
            }
            p++;
        }
    }
    *pages = out;
    return (int64_t)n;
}
static int64_t host_collect(uint32_t **pages) {
    static uint64_t (*ranges)[2];
    if (!ranges) ranges = malloc(sizeof *ranges * 4096);
    return collect_in(ranges, hos_gpu_guest_ranges(ranges, 4096), pages);
}
/* (only within the given guest ranges: the submit-time capture of the mirrored pools, a small part of the 20 ms the
   whole collection takes) */
static int64_t host_collect_in(const uint64_t (*ranges)[2], int n, uint32_t **pages) { return collect_in(ranges, n, pages); }
#else
static int64_t host_collect(uint32_t **pages) {
    int64_t n = -1;
    *pages = rx_collect_written(&n);
    return n;
}
static int64_t host_collect_in(const uint64_t (*ranges)[2], int n, uint32_t **pages) { (void)ranges, (void)n; *pages = 0; return 0; }
#endif
static void host_free_pages(uint32_t *pages) { free(pages); }
static void host_mark_written(const void *p, uint64_t n) {
#if defined(A64_WRITE_TRACK) && !defined(__EMSCRIPTEN__)
    hos_mark_written(p, (size_t)n);
#else
    (void)p, (void)n;
#endif
}

/* (the renderer's own guest memory: the address space above the heap, as the game's own regions, committed and
   zeroed; the region allocator never hands it to the game) */
static uint64_t host_guest_alloc(uint64_t size) {
    const uint64_t a = hos_region_alloc(size, 0x10000);
    if (a) memset(hos_guest_base() + a, 0, size);
    return a;
}

void hos_watch_guest_writes(const uint8_t *data, uint64_t size);   /* nvn_native.c */
static void host_watch_guest_writes(uint64_t guest, uint64_t size) { hos_watch_guest_writes(hos_guest_base() + guest, size); }
static float host_aspect_ratio(void) { return hos_aspect_ratio; }
static float host_wide_menus(uint32_t keep_mask) {   /* (MkwVkHost.wide_menus) */
    extern volatile uint32_t hos_wide_keep_mask;
    extern volatile float hos_wide_margin;
    static const char *forced;
    static int looked;
    if (!looked) looked = 1, forced = getenv("HOS_WIDE_KEEP");
    hos_wide_keep_mask = forced ? (uint32_t)strtoul(forced, NULL, 16) : keep_mask;
    /* ((Triforce) no sides beside the filled title movie, but those the row asks for beside a menu opened over it: both
       asked every time, each says its own changes in the log) */
    int rx_option(int id, int otherwise);
    const int covers = oot_movie_cover_recent(), menu = oot_menu_over_movie() || rx_option(HOS_OPT_MODS_MUSIC, 0) == 2;
    void hos_wide_ui_tick(void);   /* ((Triforce) host/hos_wide_ui.c: the HUD's and Extended menus' layout for the picture, each present) */
    hos_wide_ui_tick();
    return oot_wide_menu_margin(hos_wide_margin, covers, menu);
}
static int host_wide_backdrop(void) {
    int rx_option(int id, int otherwise);
    /* The renderer owns Mods over the title; no guest screen class reports it to oot_menu_screen_tick. */
    return oot_menu_backdrop_runs() || rx_option(HOS_OPT_MODS_MUSIC, 0) == 2;
}   /* (MkwVkHost.wide_backdrop) */
int hos_mouse_pointer(MkwVkPointer *out);   /* display.c, posix/display_sdl.c */
int hos_sdl_gyro_status(void);   /* pad_sdl.c */
extern const char *hos_romfs_dir;   /* nn_fs.c, set by hos_main.c */
static const char *host_romfs_dir(void) { return hos_romfs_dir; }
#include "hos_bench.h"   /* ((Triforce) MkwVkHost.bench: benchmark mode's panel, hos_bench_state) */
#include "audio_output_devices.h"   /* ((Triforce) 20: MkwVkHost.audio_output_*, the Audio tab's Output device row) */

#ifdef _WIN32
static unsigned char menu_key_press[256];
void hos_vk_note_key_press(unsigned key) {
    if (key < sizeof menu_key_press) __atomic_store_n(&menu_key_press[key], 1, __ATOMIC_RELAXED);
}
int hos_vk_take_key_press(int key) {
    return (unsigned)key < sizeof menu_key_press &&
           __atomic_exchange_n(&menu_key_press[key], 0, __ATOMIC_RELAXED);
}
#define host_take_key_press hos_vk_take_key_press
#else
#define host_take_key_press NULL
#endif

/* ((Triforce) MkwVkHost.screens: the window code's list, as the interface has a screen) */
static int host_screens(MkwVkScreen *out, int cap) {
    HosScreen list[16];
    int n = hos_screens(list, cap < 16 ? cap : 16);
    for (int i = 0; i < n; i++) {
        memset(&out[i], 0, sizeof out[i]);
        out[i].w = list[i].w > 0 ? (uint32_t)list[i].w : 0, out[i].h = list[i].h > 0 ? (uint32_t)list[i].h : 0;
        out[i].opens = list[i].opens;
        snprintf(out[i].name, sizeof out[i].name, "%s", list[i].name);
    }
    return n;
}
static const MkwVkHost vk_host = {
    MKWVK_API_VERSION, host_log, hos_guest_base, hos_guest_size, hos_gpu_ptr, nvn_gpu_guest, nvn_gpu_read,
    nvn_gpu_write, host_collect, host_free_pages, host_mark_written, hos_ticks, hos_now_ns, nvn_tex_layout,
    nvn_tex_level_offset, nvn_fmt_bpb, nvn_tex_level_tiles, nvn_tex_linear_stride, nvn_depth_minus_w, hos_gpu_pools,
    hos_gpu_maps_generation, nvn_vmap_generation, hos_reserved_cpus, host_collect_in, host_guest_alloc,
    host_watch_guest_writes, hos_pad_raw, hos_binding, hos_bind, host_aspect_ratio, host_take_key_press,
    hos_mouse_pointer, hos_mic_count, hos_mic_name, hos_mic_select, hos_sdl_gyro_status, hos_log_flush, hos_prompts_face,
    host_romfs_dir, host_wide_menus, hos_bench_state, hos_prompts_pad_face, host_screens, host_wide_backdrop,
    hos_audio_output_count, hos_audio_output_info, hos_audio_output_select, hos_audio_output_state,   /* ((Triforce) 20) */
    hos_mic_test,
    hos_prompts_live_parts,   /* ((Triforce) 23: the button prompts' live part, host/prompts.c) */
    hos_reset_binding, hos_rebind_control, hos_binding_is_default,   /* ((Triforce) 23: the Controls page, host/nn_hid.c) */
    hos_nvn_call_lr,   /* ((Triforce, 12-03) host/nvn_native.c: the readbacks read late by call site */
    hos_netplay,   /* ((Triforce) 33: the NetPlay tab, host/netplay.c */
    hos_ui_world_set,   /* ((Triforce) 34: host/hos_ui_tag.c) */
    hos_oot_map_query,   /* ((Triforce) the N64 menu's Map page: host/oot_map.c */
};

static const MkwVkRenderer *vk;   /* the Vulkan back end, when it was chosen and started */
static HMODULE vk_module;   /* (the last back end loaded: rx_close_asked) */

/* The game registers its first textures and samplers before the window's thread starts the renderer (NVN is up
   first): those calls are kept here and given to the renderer rx_start chose, in order. Without that the Vulkan back
   end never knew the first ~0x60 texture slots, and lit geometry sampled them as its black dummy.
   The texels the game writes then (WriteTexels) are kept too, with a copy of their data: without a renderer they went
   nowhere (Linux has no WebGPU renderer to take them), and a texture filled so at boot kept zeros in its storage. OoT's
   4x4 white placeholder is one: bound in place of the ground fog's depth, it read 0 and hid the ground fog at some camera
   angles. That happened when the window's thread started the renderer after the game had begun (windowed, not headless). */
typedef struct {
    int kind;   /* 0 texture registration, 1 sampler registration, 2 texture pool size, 3 texture finalized, 4 texture
                   made, 5 texels written */
    int id;
    nvn_tex t;
    nvn_view v;
    int has_view;
    nvn_samp_par p;
    /* (5: WriteTexels) */
    unsigned level, layer0;
    NVNcopyRegion r;
    uint64_t row, img;
    uint8_t *data;
} early_call;
static early_call *early;
static size_t n_early, cap_early;
static volatile LONG started;   /* rx_start chose (the calls go straight to the renderer from then on) */
static SRWLOCK early_lock = SRWLOCK_INIT;

static void forward(const early_call *c);
/* Keeps a call made before rx_start; 0 when the renderer is chosen already (the caller forwards it) */
static int keep_early(const early_call *c) {
    if (started) return 0;
    AcquireSRWLockExclusive(&early_lock);
    if (started) {
        ReleaseSRWLockExclusive(&early_lock);
        return 0;
    }
    if (n_early == cap_early) {
        cap_early = cap_early ? cap_early * 2 : 1024;
        early = (early_call *)realloc(early, cap_early * sizeof *early);
    }
    early[n_early++] = *c;
    ReleaseSRWLockExclusive(&early_lock);
    return 1;
}
/* rx_start: the kept calls given to the renderer chosen, then the gate opened */
static void flush_early(void) {
    AcquireSRWLockExclusive(&early_lock);
    size_t texels = 0;
    for (size_t i = 0; i < n_early; i++) {
        forward(&early[i]);
        if (early[i].kind == 5) texels++, free(early[i].data);
    }
    if (n_early)
        hos_log("rx: %zu texture and sampler calls made before the renderer started (%zu texel writes), given to it", n_early,
                texels);
    free(early);
    early = NULL, n_early = cap_early = 0;
    InterlockedExchange(&started, 1);
    ReleaseSRWLockExclusive(&early_lock);
}

/* (Triforce) The lazy write-back (the Debug tab's row, gpu/vk/vk_memory.cpp): pages of guest memory may have no access while
   the GPU's newest bytes for them are in VRAM. The CPU's own touch faults and the renderer pays it first, but the kernel,
   handed such a page by ReadFile, WriteFile and the like, fails or reads old bytes, with no fault. So every host call that
   gives guest memory to the kernel, or changes guest pages' state (a commit, a discard, a decommit), calls
   hos_guest_io_begin with the range first and hos_guest_io_end with what it returned after it: what is owed there is copied
   down, and no page is protected until the end. With the row off, or without the Vulkan back end, both return at once.
   tests/test_lazy_wb_host.py finds the kernel calls in host/ that do neither. */
static int (*volatile lazy_io_begin)(const void *, uint64_t);   /* (the back end's mkwvk_lazy_io_begin, once it runs) */
static void (*volatile lazy_io_end)(int);
int hos_guest_io_begin(const void *p, uint64_t n) {
    int (*begin)(const void *, uint64_t) = lazy_io_begin;
    if (!begin || !n) return 0;
    const int away = hos_vcore_away();   /* (it may wait for the GPU: no virtual core held meanwhile, as rx_guest_imported) */
    const int held = begin(p, n);
    if (away) hos_vcore_back();
    return held;
}
void hos_guest_io_end(int held) {
    void (*end)(int) = lazy_io_end;
    if (held && end) end(held);
}

/* (Triforce, gpu/vk/async_rules.h) The replay on a thread of the back end's own (RX_VK_ASYNC=1, off by default): what the host
   does differently then. rx_async_replay: whether it is on (the back end reads the same switch). rx_nvn_submit_waits: the events
   the submit this thread makes next waits for (nvn_native.c resolve_deferred sees the wait ops), so that a signal of the CPU's
   takes its capture only when a submission handed over may still wait for it. rx_nvn_replay_idle_wait: the game's present poll
   waits for the replay thread without looking while its frame is still recorded (hos_thread.c present_poll); 1 when the thread
   has nothing left, or there is none. Both back end calls are found by name, as the lazy write-back's; without them nothing is
   told and the wait returns at once */
static void (*volatile submit_waits_fn)(const uint64_t *, int);   /* (the back end's mkwvk_submit_waits, once it runs) */
/* ((Triforce, 11-22, the performance audit's THREAD-25) the back end's mkwvk_invalidate_quick, once it runs: rx_nvn_invalidate) */
static int (*volatile invalidate_quick_fn)(uint64_t, uint64_t);
static int (*volatile replay_idle_wait_fn)(uint64_t);
int rx_async_replay(void) {
    static volatile int on = -1;
    if (on < 0) {
        const char *e = getenv("RX_VK_ASYNC");
        if (e) {
            on = atoi(e) != 0;
        } else if (vk && vk->option) {
            /* ((Triforce) unset: the renderer's answer, resolved once (HOS_OPT_RENDER_THREAD: the Debug tab's Threaded rendering
               row or RX_VK_THREADED, gpu/vk/threaded_rendering.h; Auto by default, Off 0 as before) */
            on = vk->option(HOS_OPT_RENDER_THREAD) > 0;
        } else {
            /* (asked before the renderer runs: hos_reserved_cpus at its device's pick. RX_VK_THREADED=1 or on says it already;
               otherwise off for now, and asked again) */
            const char *t = getenv("RX_VK_THREADED");
            return t && (!strcmp(t, "1") || !_stricmp(t, "on"));
        }
    }
    return on;
}
void rx_nvn_submit_waits(const uint64_t *events, int n) {
    void (*fn)(const uint64_t *, int) = submit_waits_fn;
    if (fn) fn(events, n);
}
int rx_nvn_replay_idle_wait(uint64_t timeout_ns) {
    int (*fn)(uint64_t) = replay_idle_wait_fn;
    return fn ? fn(timeout_ns) : 1;
}

/* dll: mkw_vk.dll (our Vulkan back end) or mkw_eden.dll (Eden's renderer driven natively, gpu/eden): one export */
static const MkwVkRenderer *load_vulkan(const char *dll) {
    char path[MAX_PATH];
    const DWORD n = GetModuleFileNameA(NULL, path, MAX_PATH);
    char *slash = n ? (strrchr(path, '\\') ? strrchr(path, '\\') : strrchr(path, '/')) : NULL;   /* (linux: '/') */
    if (!slash || (size_t)(slash + 1 - path) + strlen(dll) >= sizeof path) return NULL;   /* (a path near MAX_PATH) */
    memcpy(slash + 1, dll, strlen(dll) + 1);
    HMODULE m = LoadLibraryA(path);
    if (!m) {
#ifdef _WIN32
        hos_log("rx: RX_BACKEND=vulkan, but %s did not load (%lu): WebGPU", path, GetLastError());
#else   /* ((Triforce, 11-24, after Source A's) why, as dlerror() said: a missing file, a glibc too old, a wrong ELF class. The
           line names the file LoadLibraryA opened (the .so) and drops dlerror()'s leading "<that file>: ", so the path,
           home folder included, is in it once. Linux has no WebGPU: nothing is drawn) */
        char *ext = strrchr(path, '.');
        if (ext && !strcmp(ext, ".dll")) strcpy(ext, ".so");
        const char *why = hos_load_error();
        const size_t n_path = strlen(path);
        if (!strncmp(why, path, n_path) && !strncmp(why + n_path, ": ", 2)) why += n_path + 2;
        hos_log("rx: RX_BACKEND=vulkan, but %s did not load (%s): nothing is drawn", path, why);
#endif
        return NULL;
    }
    vk_module = m;
    mkwvk_init_fn init = (mkwvk_init_fn)(void *)GetProcAddress(m, "mkwvk_init");
    const MkwVkRenderer *r = init ? init(&vk_host) : NULL;
    if (!r || r->version != MKWVK_API_VERSION) {
        hos_log("rx: the Vulkan back end did not start: WebGPU");
        return NULL;
    }
    return r;
}

int rx_start(void *hwnd) {
    const char *b = getenv("RX_BACKEND");
    const int eden = b && !_stricmp(b, "eden");
    if (!b || !_stricmp(b, "vulkan") || eden) {   /* (hookshot: Vulkan unless told otherwise; a started game has no RX_BACKEND) */
        const char *dll = eden ? "mkw_eden.dll" : "triforce_vk.dll";
        const MkwVkRenderer *r = load_vulkan(dll);
        if (r && r->start(hwnd)) {
            vk = r;
            /* (Triforce: the lazy write-back's two calls, hos_guest_io_begin above; a back end without them has none) */
            lazy_io_end = (void (*)(int))(void *)GetProcAddress(vk_module, "mkwvk_lazy_io_end");
            if (lazy_io_end)
                lazy_io_begin = (int (*)(const void *, uint64_t))(void *)GetProcAddress(vk_module, "mkwvk_lazy_io_begin");
            /* (Triforce: the replay thread's two calls, rx_async_replay above; a back end without them has none) */
            submit_waits_fn = (void (*)(const uint64_t *, int))(void *)GetProcAddress(vk_module, "mkwvk_submit_waits");
            replay_idle_wait_fn = (int (*)(uint64_t))(void *)GetProcAddress(vk_module, "mkwvk_replay_idle_wait");
            /* ((Triforce, THREAD-25) an invalidate with nothing to wait for; a back end without it is asked nothing) */
            invalidate_quick_fn = (int (*)(uint64_t, uint64_t))(void *)GetProcAddress(vk_module, "mkwvk_invalidate_quick");
            /* ((Triforce, 12-04) #bug-tracker "Linux: the log names triforce_vk.dll ...": the library's name as it was opened,
               the .so on Linux (load_vulkan's own name change), so a log's reader does not take a Linux log for a Windows one */
#ifdef _WIN32
            hos_log("rx: renderer: %s (%s)", eden ? "Eden's" : "Vulkan", dll);
#else
            hos_log("rx: renderer: %s (%s)", eden ? "Eden's" : "Vulkan", eden ? "mkw_eden.so" : "triforce_vk.so");
#endif
            flush_early();
            return 1;
        }
        if (r) hos_log("rx: the Vulkan back end could not start on the window: WebGPU");
    }
    const int ok = wgr_start(hwnd);
    flush_early();
    return ok;
}
/* (hookshot) hookshot --prepare-shaders: the Vulkan back end started with no window and no game, which prepares
   every shader in its start (gpu/vk/vk_main.cpp started_up) and is then let go. 0 when there is no usable Vulkan */
int rx_prepare_shaders(void) {
    const MkwVkRenderer *r = load_vulkan("triforce_vk.dll");
    return r && r->start(NULL);
}
/* (hookshot) the window is being closed: a back end still preparing its shaders stops and keeps what it made first (a few
   seconds at most). One without the export (an older one) has nothing to keep */
void rx_close_asked(void) {
    /* ((Triforce) first, before anything that takes time: the player asked to quit, so however the process ends from here
       (a second close of a window that stopped answering) it is no crash (host/hos_crash_record.c, hos_crash_dialog.h) */
    { void hos_crash_quit_asked(void); hos_crash_quit_asked(); }
    if (!vk_module) return;
    void (*close_asked)(void) = (void (*)(void))(void *)GetProcAddress(vk_module, "mkwvk_close_asked");
    if (close_asked) close_asked();
}
/* ((Triforce) Right handed Link: the mirrored shield's turns (host/oot_right_handed.c) to the back end, which turns the faces of its draws
   (gpu/vk/vk_draw.cpp mirror_draw_reflected); an older back end without the export: nothing */
void hos_vk_mirror_publish(const float *turns, int n) {
    static void (*publish)(const float *, int);
    static HMODULE looked;
    if (!vk_module) return;
    if (looked != vk_module) looked = vk_module, publish = (void (*)(const float *, int))(void *)GetProcAddress(vk_module, "hos_vk_mirror_publish");
    if (publish) publish(turns, n);
}
/* ((Scout, 11-26) right-handed: his mirrored center bones' frames and the reflections of the game's own (host/oot_right_handed.c
   mirror_frames_publish) to the back end, which draws an effect laid out in one of them in the reflection (gpu/vk/vk_draw.cpp
   mirror_effect_frame_fix); an older back end without the export: nothing */
void hos_vk_mirror_frames_publish(const float *pairs, int n) {
    static void (*publish)(const float *, int);
    static HMODULE looked;
    if (!vk_module) return;
    if (looked != vk_module) looked = vk_module, publish = (void (*)(const float *, int))(void *)GetProcAddress(vk_module, "hos_vk_mirror_frames_publish");
    if (publish) publish(pairs, n);
}
void rx_resize(int width, int height) { vk ? vk->resize(width, height) : wgr_resize(width, height); }
const char *rx_describe(void) { return vk ? vk->describe() : wgr_describe(); }
void rx_stats(int64_t *draws, int64_t *skipped, int64_t *pipelines) {
    vk ? vk->stats(draws, skipped, pipelines) : wgr_stats(draws, skipped, pipelines);
}
void rx_nvn_submit(const uint64_t *handles, int n) { vk ? vk->nvn_submit(handles, n) : wgr_nvn_submit(handles, n); }
void rx_nvn_submit_q(const uint64_t *handles, int n, uint64_t queue) {
    if (vk && vk->nvn_submit_q) vk->nvn_submit_q(handles, n, queue);
    else rx_nvn_submit(handles, n);
}
/* (HOS_NVN_HOLD=2, nvn_native.c held_flush_why) the next submit on this thread is a held one: the game's thread that made it is
   already running again, so its capture copies every page before the replay (gpu/vk/vk_replay.cpp mkwvk_submit_held) */
void rx_nvn_submit_held(int on) {
    static void (*fn)(int);
    static int looked;
    if (!looked) {
        if (vk_module) fn = (void (*)(int))(void *)GetProcAddress(vk_module, "mkwvk_submit_held");
        looked = 1;
    }
    if (fn) fn(on);
}
uint64_t rx_nvn_fence(void) { return vk ? vk->nvn_fence() : wgr_nvn_fence(); }
uint64_t rx_nvn_fence_q(uint64_t queue) { return vk && vk->nvn_fence_q ? vk->nvn_fence_q(queue) : rx_nvn_fence(); }
uint64_t rx_nvn_pushed(void) { return vk ? vk->nvn_pushed() : wgr_nvn_pushed(); }
uint64_t rx_nvn_replayed(void) { return vk ? vk->nvn_replayed() : wgr_nvn_replayed(); }
int rx_nvn_wait(uint64_t fence, uint64_t timeout_ns) {
    return vk ? vk->nvn_wait(fence, timeout_ns) : wgr_nvn_wait(fence, timeout_ns);
}
void rx_wait_writebacks_reading(const void *p, uint64_t n) {
    vk ? vk->wait_writebacks_reading(p, n) : wgr_wait_writebacks_reading(p, n);
}
void rx_nvn_finish(void) { vk ? vk->nvn_finish() : wgr_nvn_finish(); }
static volatile LONG presents;   /* (the frames shown, for the camera jitter below) */
void rx_nvn_present(const nvn_tex *t, const int crop[4]) {
    InterlockedIncrement(&presents);
    vk ? vk->nvn_present(t, crop) : wgr_nvn_present(t, crop);
}
/* (hookshot, nx2/oot_jitter.py) the temporal upscaler's camera jitter (NVIDIA DLSS, AMD FSR 4: gpu/vk/vk_temporal.cpp): this frame's sub-pixel offset of the scene's projection, in clip
   space (what P[0][2] and P[1][2] get), into out, for the projection matrix at guest address projection (row major, as the
   game fills its views' uniform buffers from it); 0 when there is none: DLSS and FSR off (or a renderer without them: rx_option
   HOS_OPT_DLSS_JITTER_W and _H, the scene's size in pixels, are 0), or a projection that is not one of the picture's
   (gpu/vk/dlss_math.h dlss_jitter_clip: a shadow map's, the HUD's). The renderer reads the offset back from
   the camera's uniform buffer (gpu/vk/vk_temporal.cpp), so this only has to pick sub-pixel offsets that cover a pixel evenly:
   the Halton (2, 3) sequence, over as many frames as the upscaler's scale wants (HOS_OPT_DLSS_JITTER_PHASES: gpu/vk/dlss_math.h
   dlss_jitter_phases, 8 for DLAA up to 64). */
int hos_dlss_jitter_clip(uint64_t projection, float out[2]) {
    /* ((Triforce, version 22) the renderer's sample whole (jitter_sample): the size and the sequence's length asked one at a
       time were three answers a resize or a scale change could fall between. And the frame's cache under a lock of its
       own, the frame read under it: two views asking at once never take a cache still being filled, or one rolled back to
       an older frame. A renderer without it: the three questions, as before) */
    static SRWLOCK lock = SRWLOCK_INIT;
    static LONG at = -1;
    static MkwVkJitter jitter;
    MkwVkJitter sample;
    AcquireSRWLockExclusive(&lock);
    const LONG frame = presents;
    if (frame != at) {   /* (asked once a frame: the renderer's lock is not taken for every view) */
        at = frame;
        jitter = (MkwVkJitter){0};
        if (vk && vk->jitter_sample) {
            vk->jitter_sample(&jitter);
        } else {
            jitter.width = (uint32_t)rx_option(HOS_OPT_DLSS_JITTER_W, 0), jitter.height = (uint32_t)rx_option(HOS_OPT_DLSS_JITTER_H, 0);
            jitter.phases = (uint32_t)rx_option(HOS_OPT_DLSS_JITTER_PHASES, 16);
        }
    }
    sample = jitter;
    ReleaseSRWLockExclusive(&lock);
    float p[16];
    memcpy(p, GP(projection), sizeof p);
    extern volatile float hos_wide_ratio;
    return dlss_jitter_clip(p, hos_wide_ratio, (unsigned)frame, (int)sample.phases, (float)sample.width, (float)sample.height, out);
}
static void forward(const early_call *c) {
    switch (c->kind) {
    case 0: {
        const nvn_view *v = c->has_view ? &c->v : NULL;
        vk ? vk->nvn_register_texture(c->id, &c->t, v) : wgr_nvn_register_texture(c->id, &c->t, v);
        break;
    }
    case 1: vk ? vk->nvn_register_sampler(c->id, &c->p) : wgr_nvn_register_sampler(c->id, &c->p); break;
    case 2: vk ? vk->nvn_set_texture_pool_size(c->id) : wgr_nvn_set_texture_pool_size(c->id); break;
    case 3: vk ? vk->nvn_texture_released(&c->t) : wgr_nvn_texture_released(&c->t); break;
    case 4: if (vk && vk->nvn_texture_created) vk->nvn_texture_created(&c->t); break;
    case 5:
        vk ? vk->nvn_write_texels(&c->t, c->level, c->layer0, &c->r, c->data, c->row, c->img)
           : wgr_nvn_write_texels(&c->t, c->level, c->layer0, &c->r, c->data, c->row, c->img);
        break;
    }
}
void rx_nvn_register_texture(int id, const nvn_tex *t, const nvn_view *v) {
    if (!started && t) {
        early_call c = {0, id};
        c.t = *t;
        if (v) c.v = *v, c.has_view = 1;
        if (keep_early(&c)) return;
    }
    vk ? vk->nvn_register_texture(id, t, v) : wgr_nvn_register_texture(id, t, v);
}
void rx_nvn_register_sampler(int id, const nvn_samp_par *p) {
    if (!started && p) {
        early_call c = {1, id};
        c.p = *p;
        if (keep_early(&c)) return;
    }
    vk ? vk->nvn_register_sampler(id, p) : wgr_nvn_register_sampler(id, p);
}
void rx_nvn_set_texture_pool_size(int n) {
    if (!started) {
        early_call c = {2, n};
        if (keep_early(&c)) return;
    }
    vk ? vk->nvn_set_texture_pool_size(n) : wgr_nvn_set_texture_pool_size(n);
}
void rx_nvn_texture_released(const nvn_tex *t) {
    if (!started && t) {
        early_call c = {3, 0};
        c.t = *t;
        if (keep_early(&c)) return;
    }
    vk ? vk->nvn_texture_released(t) : wgr_nvn_texture_released(t);
}
void rx_nvn_texture_created(const nvn_tex *t) {
    if (!started && t) {
        early_call c = {4, 0};
        c.t = *t;
        if (keep_early(&c)) return;
    }
    if (vk && vk->nvn_texture_created) vk->nvn_texture_created(t);
}
void rx_nvn_program_released(const nvn_prog *p) { vk ? vk->nvn_program_released(p) : wgr_nvn_program_released(p); }
/* ((Triforce, 12-03) the game may run one frame ahead of the GPU now (host/nvn_native.c): the Vulkan back end's answer; never
   with the WebGPU renderer, nor a back end without the call */
int rx_nvn_ahead_ok(void) { return vk && vk->nvn_ahead_ok ? vk->nvn_ahead_ok() : 0; }
void rx_nvn_program_created(const nvn_prog *p) {
    if (vk && vk->nvn_program_created) vk->nvn_program_created(p);
}
/* ((Triforce, 11-21, the performance audit's THREAD-20, after Source A's) ReadTexels and WriteTexels reach the back end, which
   waits for all the GPU work submitted (its finish) and then for the replay's lock: a GPU drain of 6 ms and more, at an
   area's arrival and at boot, where the game calls them from its loading threads. The thread kept its virtual core through
   that wait, and the game threads allowed only on that core waited with it, up to the 250 ms escape. No guest code runs in
   the call, so the core is given up for it, as around rx_nvn_invalidate below. HOS_TEXELS_KEEP_CORE=1: kept, as before */
static int texels_keep_core(void) {
    static int keep = -1;
    if (keep < 0) {
        const char *e = getenv("HOS_TEXELS_KEEP_CORE");
        keep = e && atoi(e) != 0;
    }
    return keep;
}
void rx_nvn_read_texels(const nvn_tex *t, unsigned level, unsigned layer0, const NVNcopyRegion *r, uint8_t *dst,
                        size_t row, size_t img) {
    const int away = texels_keep_core() ? 0 : hos_vcore_away();
    vk ? vk->nvn_read_texels(t, level, layer0, r, dst, row, img) : wgr_nvn_read_texels(t, level, layer0, r, dst, row, img);
    if (away) hos_vcore_back();
}
void rx_nvn_write_texels(const nvn_tex *t, unsigned level, unsigned layer0, const NVNcopyRegion *r, const uint8_t *src,
                         size_t row, size_t img) {
    if (!started && t && r && src) {   /* (kept with a copy of the data: the caller's buffer is its own again on return) */
        int bw = 1, bh = 1;
        const int bpb = nvn_fmt_bpb(t->d.format, &bw, &bh);
        if (bpb > 0 && bw > 0 && bh > 0 && r->width > 0 && r->height > 0) {
            const uint64_t wb = (uint64_t)((r->width + bw - 1) / bw) * (uint64_t)bpb, hb = (uint64_t)((r->height + bh - 1) / bh);
            const uint64_t depth = r->depth > 0 ? (uint64_t)r->depth : 1;
            /* (the bytes the copy reads: the last row of the last slice ends the data, whatever the strides) */
            const uint64_t n = (depth - 1) * img + (hb - 1) * row + wb;
            early_call c = {5, 0};
            c.t = *t, c.level = level, c.layer0 = layer0, c.r = *r, c.row = row, c.img = img;
            c.data = (uint8_t *)malloc(n);
            if (c.data) {
                memcpy(c.data, src, n);
                if (keep_early(&c)) return;
                free(c.data);
            }
        }
    }
    /* ((Triforce, 11-21, THREAD-20) as the read: no core held through the back end's wait. The early path above never waits) */
    const int away = texels_keep_core() ? 0 : hos_vcore_away();
    vk ? vk->nvn_write_texels(t, level, layer0, r, src, row, img)
       : wgr_nvn_write_texels(t, level, layer0, r, src, row, img);
    if (away) hos_vcore_back();
}
void rx_nvn_invalidate(uint64_t gpu, uint64_t size) {
    /* ((Triforce, 11-22, the performance audit's THREAD-25, after Source A's) The game invalidates each shape's 64-byte
       occlusion slot, per view, and nearly none of those calls has anything to wait for; each gave the core up and queued
       for it again. The back end is asked first, without a lock and without a wait (gpu/vk/page_marks.h has what it
       looks at): 1, and the call is left out with the core kept. It answers 0 unless RX_VK_INVALIDATE_QUICK=1 */
    if (vk && invalidate_quick_fn && invalidate_quick_fn(gpu, size)) return;
    /* The callback can wait for replay or GPU write-back: let another guest thread use this core meanwhile. */
    const int away = hos_vcore_away();
    int hos_ft_on(void);
    double hos_ft_ms(void);
    const int ft = hos_ft_on();   /* (Triforce, 11-14: a readback that waited 0.2 ms or more, nvn_native.c HOS_FT) */
    const int64_t t0 = ft ? hos_now_ns() : 0;
    vk ? vk->nvn_invalidate(gpu, size) : wgr_nvn_invalidate(gpu, size);
    if (ft && hos_now_ns() - t0 >= 200000)
        hos_log("ft %.3f readback %#llx +%#llx waited %.2f ms", hos_ft_ms(), (unsigned long long)gpu, (unsigned long long)size,
                (hos_now_ns() - t0) / 1e6);
    if (away) hos_vcore_back();
}
int rx_guest_imported(uint64_t lo, uint64_t hi) {
    /* (mkw-recomp 16bc3bc: it takes the back end's pool lock, which the replay holds at times: no virtual core held) */
    const int away = hos_vcore_away();
    const int r = vk && vk->guest_imported ? vk->guest_imported(lo, hi) : 0;
    if (away) hos_vcore_back();
    return r;
}
/* (Triforce) The census's give-back (hos_mem.c census_offer): release(lo, hi) is run by the Vulkan back end with its import
   locks held, and only where no import holds the pages (its mkwvk_guest_release, found by name: MkwVkHost and MkwVkRenderer
   stay as they are), so that none can lock them between the question and the decommit. 1: given back, 0: not (an import holds
   them, or release refused), -2: a back end without the export (nothing given back). Without the Vulkan back end nothing
   imports guest memory (rx_guest_imported's answer then), and release runs at once */
int rx_guest_release(uint64_t lo, uint64_t hi, int (*release)(uint64_t lo, uint64_t hi)) {
    if (!vk) return release(lo, hi) ? 1 : 0;
    static int (*volatile fn)(uint64_t, uint64_t, int (*)(uint64_t, uint64_t));
    static volatile int looked;
    if (!looked) {
        fn = (int (*)(uint64_t, uint64_t, int (*)(uint64_t, uint64_t)))(void *)GetProcAddress(vk_module, "mkwvk_guest_release");
        looked = 1;
    }
    if (!fn) return -2;
    const int away = hos_vcore_away();   /* (as rx_guest_imported: the back end's pool lock) */
    const int r = fn(lo, hi, release);
    if (away) hos_vcore_back();
    return r == 1 ? 1 : 0;
}
/* ((Triforce, 12-01) The ranges of guest memory whose Vulkan imports were freed since the last ask (the back end's
   mkwvk_freed_ranges, found by name): hos_mem.c hos_mem_zero_give_back looks there for pages to give back. The count, 0 when
   there is no such back end */
int rx_freed_ranges(uint64_t (*out)[2], int max) {
    if (!vk || max <= 0) return 0;
    static int (*volatile fn)(uint64_t (*)[2], int);
    static volatile int looked;
    if (!looked) {
        fn = (int (*)(uint64_t (*)[2], int))(void *)GetProcAddress(vk_module, "mkwvk_freed_ranges");
        looked = 1;
    }
    return fn ? fn(out, max) : 0;
}
/* (Triforce) The census's second line (mkw_glue.c census_main): the Vulkan back end's big holders of memory, as text (its
   mkwvk_memory_holders, found by name). Its length, 0 when there is none */
int rx_memory_holders(char *out, size_t n) {
    if (!vk || !n) return 0;
    static int (*volatile fn)(char *, size_t);
    static volatile int looked;
    if (!looked) {
        fn = (int (*)(char *, size_t))(void *)GetProcAddress(vk_module, "mkwvk_memory_holders");
        looked = 1;
    }
    out[0] = 0;
    return fn ? fn(out, n) : 0;
}
/* (nvn_native.c: the CPU set an event's value) in order with the submits, for the GPU's waits on it */
/* (Triforce) An input recording's playback answers the Debug tools rows it holds (host/input_movie.c): the player's menu
   changes nothing in a replay, nor the replay the player's menu. With nothing played, one atomic load */
#include "input_movie.h"
_Static_assert(MOVIE_OPT_HEARTS == HOS_OPT_CHEAT_HEARTS && MOVIE_OPT_FLIGHT == HOS_OPT_CHEAT_FLIGHT &&
               MOVIE_OPT_CAMERA == HOS_OPT_CHEAT_CAMERA && MOVIE_OPT_SPEED == HOS_OPT_CHEAT_SPEED &&
               MOVIE_OPT_DAMAGE == HOS_OPT_DAMAGE_TAKEN, "host/input_movie.h's Debug tools rows are vk_api.h's");
int hos_input_movie_option(int id, int *v);
int rx_option(int id, int otherwise) {
    int v;
    if (hos_input_movie_option(id, &v)) return v;
    return vk && vk->option ? vk->option(id) : otherwise;
}
/* (Triforce VR) the renderer's VR table (gpu/vk/vk_xr.cpp), for host/vr_game.c, nn_hid.c and nn_vi.c; NULL without one */
const MkwVkXr *rx_xr(void) {
    static const MkwVkXr *xr;
    if (!xr && vk && vk->xr) xr = vk->xr();
    return xr;
}
/* ((Triforce, 11-22, N64 Classic) the cursor under its TV's curve: where the game's picture under it was drawn (vk_api.h
   screen_point); as it is without the renderer's answer */
void rx_screen_point(int *x, int *y, int w, int h) { if (vk && vk->screen_point) vk->screen_point(x, y, w, h); }
void rx_option_set(int id, int value) { if (vk && vk->option_set) vk->option_set(id, value); }
/* ((Triforce, version 27) the renderer's radial menus' table (gpu/vk/radial_menu.cpp), for host/radial_menu_game.c; NULL with
   the WebGPU renderer or before the back end starts */
const MkwVkRadialMenu *rx_radial_menu(void) {
    static const MkwVkRadialMenu *table;
    const MkwVkRadialMenu *t = __atomic_load_n(&table, __ATOMIC_ACQUIRE);
    if (!t && vk && vk->radial_menu) __atomic_store_n(&table, t = vk->radial_menu(), __ATOMIC_RELEASE);
    return t;
}
/* ---- (Triforce) the control bridge (host/control.c, HOS_CONTROL): the Vulkan back end's, none with WebGPU (0) ---- */
#include "control.h"
int rx_control_frame_info(int64_t *presents, int64_t *draws, int *width, int *height) {
    if (!vk || !vk->frame_info) return 0;
    vk->frame_info(presents, draws, width, height);
    return 1;
}
int rx_control_shot(const char *path, int64_t after, void (*done)(void *ctx, int64_t present, int ok), void *ctx) {
    return vk && vk->shot ? vk->shot(path, after, done, ctx) : 0;
}
#define CTL_SAME(f) (sizeof ((HosControlSetting *)0)->f == sizeof ((MkwVkSetting *)0)->f)
_Static_assert(CTL_SAME(key) && CTL_SAME(name) && CTL_SAME(text) && CTL_SAME(tab), "control.h and vk_api.h: one setting");
#undef CTL_SAME
static void control_setting_copy(HosControlSetting *to, const MkwVkSetting *from) {   /* (the same fields, field by field) */
    memcpy(to->key, from->key, sizeof to->key), memcpy(to->name, from->name, sizeof to->name);
    memcpy(to->text, from->text, sizeof to->text), memcpy(to->tab, from->tab, sizeof to->tab);
    to->value = from->value, to->lo = from->lo, to->hi = from->hi, to->step = from->step;
    to->restart = from->restart, to->fixed = from->fixed;
}
int rx_control_setting(int index, HosControlSetting *out) {
    MkwVkSetting s;
    if (!vk || !vk->setting || !vk->setting(index, &s)) return 0;
    control_setting_copy(out, &s);
    return 1;
}
int rx_control_setting_set(const char *key, int value, HosControlSetting *out) {
    MkwVkSetting s;
    memset(&s, 0, sizeof s);
    const int r = vk && vk->setting_set ? vk->setting_set(key, value, &s) : 0;
    if (r) control_setting_copy(out, &s);
    return r;
}
void rx_nvn_event_signal(uint64_t gpu, uint32_t value) {
    if (vk && vk->nvn_event_signal) vk->nvn_event_signal(gpu, value);
}
/* (nvn_native.c: virtual pages about to be unmapped or remapped) the Vulkan back end writes what the GPU drew there into
   their memory first */
void rx_nvn_vmap_changing(uint64_t gpu, uint64_t size) {
    /* (mkw-recomp 16bc3bc: it may wait for the replay and the GPU's texels: no virtual core held meanwhile) */
    const int away = hos_vcore_away();
    if (vk && vk->nvn_vmap_changing) vk->nvn_vmap_changing(gpu, size);
    if (away) hos_vcore_back();
}
void rx_nvn_pool_created(uint64_t gpu, uint64_t size) {
    if (vk && vk->nvn_pool_created) vk->nvn_pool_created(gpu, size);
}
