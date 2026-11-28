/* nn::codec's hardware video decoders (VP8/VP9 here) and their image pools, on FFmpeg's libavcodec (the static
   libraries in Eglantine's package cache: work/eg/.cache/cpm/ffmpeg). MKW's movie library (subsdk0, movie::) plays
   its WebM movies through them: the cup openings, the courses' billboards, the emblems.

   How the library uses them (subsdk0, movie::detail::VideoDecoderBuffer): each picture buffer is an image pool of
   one image, sized by MakeDecodeImagePreference + CalculateDecoderImagePoolBuffer, registered with the decoder by
   index (RegisterXDecoderBuffer). It submits each compressed frame (SubmitXDecoderInputBuffer), takes finished
   pictures by buffer index (AcquireXDecoderOutputBuffer, GetXDecoderOutputBufferProperties), reads them back to
   its own memory as RGBA or NV12 (ReadDecoderOutputImageRgba / Nv12) and gives the buffer back (Release).

   Here a submission is kept and decoded later (ahead of the game by a host thread of the decoder's, see
   decode_ahead_main; else in the Acquire); a finished picture waits in a queue until an Acquire puts it in the first
   free registered buffer (host memory: the pool's guest memory is not used). The video service itself (nn::gsv) is
   not emulated: nn::codec::video::Initialize does nothing. */
#include "hos.h"
#include "host_alloc.h"   /* ((Triforce, 11-22, OS-04) allocations that wait at Windows' commit limit before they answer NULL) */
#include "video_av1.h"    /* ((Triforce, 11-22, IO-32) which AV1 decoder goes first on Windows) */
#include "video_movie.h"  /* ((Triforce, 11-22, IO-32) what a movie cost to decode, and its line) */
#include "video_nv12.h"   /* ((Triforce, 11-22, IO-36) a decoded picture kept as NV12 alone) */
#include "video_catchup.h" /* ((Triforce, 11-22, THREAD-82) how far dec_acquire decodes ahead to catch up) */
#include "video_input.h"  /* ((Triforce, 11-22, IO-34) how many submissions the decoder holds before it refuses one) */
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#ifdef _WIN32
#include <shellapi.h>
#endif
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>

#define RESULT_NO_OUTPUT 0x2a1ca   /* (a failure: "no picture yet"; the library polls again) */
#define POOL_MAGIC 0x4c4f4f50u     /* 'POOL' */
#define DEC_MAGIC 0x43454456u      /* 'VDEC' */
#define PREF_MAGIC 0x46455250u     /* 'PREF' */
#define MAX_SLOTS 16
#define MAX_QUEUE 16   /* ((Triforce) 8 before the pictures were decoded ahead: room for the most HOS_VIDEO_DECODE_AHEAD takes, 14) */

static int video_log(void) {   /* HOS_VIDEO_LOG=1: submissions and acquisitions */
    static int on = -1;
    if (on < 0) on = getenv("HOS_VIDEO_LOG") != NULL;
    return on;
}

void hos_system_event_init(uint64_t key, int autoclear);   /* nn_os_sync.c */
void hos_system_event_signal(uint64_t key);
void hos_system_event_clear(uint64_t key);          /* ((Triforce, 11-22, IO-34) these two under a host lock: no checkpoint) */
void hos_system_event_signal_held(uint64_t key);
void hos_host_thread_register_self(const char *name);      /* hos_prof.c */

/* an image pool: its pictures, w x h, as RGBA and as NV12 (both kept: the reader asks for either) */
typedef struct {
    int w, h, format, count;
    uint8_t *rgba, *nv12;
    uint64_t mem, mem_size;   /* (hookshot) the pool's guest memory: where the hardware decoder writes its pictures */
    int rgba_stale;           /* (hookshot) its NV12 picture not converted to RGBA yet (pool_rgba, when it is asked for) */
    int read_by_api;          /* (hookshot) read through ReadDecoderOutputImage*: no copy into its memory (dec_acquire) */
    struct SwsContext *sws;   /* (that conversion's) */
} Pool;
/* the preference MakeDecodeImagePreference returns (the caller's buffer is larger: only these fields are ours) */
typedef struct { uint32_t magic; uint16_t w, h; uint32_t format, tiling; } Pref;

/* (rgba NULL: a picture decoded as NV12 is kept as that alone; its pool makes the RGBA if a reader wants it) */
typedef struct { uint8_t *rgba, *nv12; int w, h; int64_t pts; int last; } Picture;
/* a submission waiting to be decoded (pkt NULL: the stream's end) */
typedef struct Pending { AVPacket *pkt; struct Pending *next; } Pending;
#ifdef _WIN32
/* (hookshot, issue 380) once, when Windows has no AV1 decoder: OoT's movies are AV1, and Windows decodes it only with
   Microsoft's free "AV1 Video Extension" (preinstalled on most PCs, not all). Yes opens its Store page */
static DWORD WINAPI av1_notice(LPVOID unused) {
    (void)unused;
    if (MessageBoxA(NULL, "The game's movies need Microsoft's free \"AV1 Video Extension\", which this PC doesn't have, so they "
                          "show black (the sound plays).\n\nOpen its page in the Microsoft Store now? Install it, then start the game again.",
                    "Triforce", MB_YESNO | MB_ICONINFORMATION | MB_SETFOREGROUND) == IDYES)
        ShellExecuteA(NULL, "open", "ms-windows-store://pdp/?ProductId=9MVZQVXJBQ9V", NULL, NULL, SW_SHOWNORMAL);
    return 0;
}
#endif
/* (hookshot) host/mf_av1.c: AV1 on Media Foundation (Windows' decoder, in hardware where the GPU has one).
   (Triforce) It needs Microsoft's AV1 Video Extension, which not every PC has: without it the movies are decoded here, by
   dav1d, when the FFmpeg the build links has it (the Tools' FFmpeg with AV1; nx2/build.py takes whichever is there), as
   NX2navi decodes them always. No notice and no black movies then. HOS_AV1=dav1d: dav1d first, for tests;
   HOS_AV1_MISSING=1: as if the extension were missing.
   (Triforce, 11-22, the performance audit's IO-32, after Source A's) The order is the other way round now: dav1d first
   where that FFmpeg has it, Media Foundation when it has not or when libdav1d does not open (video_av1.h). Media
   Foundation's path here decodes in software on every GPU (mf_av1.c takes the synchronous decoder, with no D3D
   manager), and its decode time was never seen: each movie now says in the log what it took (video_movie.h).
   HOS_AV1=mf: Media Foundation first, as before. */
typedef void (*mf_av1_picture_fn)(void *user, const uint8_t *y, const uint8_t *uv, int w, int h, int stride, int64_t pts);
void *mf_av1_open(int w, int h, int tell);
void mf_av1_decode(void *m, const uint8_t *data, size_t n, int64_t pts, mf_av1_picture_fn fn, void *user);
void mf_av1_flush(void *m);
void mf_av1_close(void *m);

/* (Triforce, the AMD limits work) The rules of decoding ahead (decode_ahead_main), without the decoder: cut out and run by
   tests/test_video_decode_ahead.py.
   HOS_VIDEO_DECODE_AHEAD into the pictures kept decoded ahead of the game: unset or 1, VIDEO_AHEAD_PICTURES; 0 (or no
   number), none: decoded in the game's call, as before; 2 and more, that many, with two places of the queue left over.
   A 1080p picture is 3.1 MB as NV12 (Media Foundation's), so twelve ahead are ~37 MB; libavcodec's are kept as RGBA too,
   11.4 MB each, ~137 MB. Twelve are 200 ms of a movie at 60 pictures a second: the title's movie has single pictures
   that take 80-200 ms to decode, and in the lab six ahead still left an acquire waiting 30 ms twice in 600 (the title
   with the menu loading over it), twelve none */
enum { VIDEO_AHEAD_PICTURES = 12, VIDEO_LATE_NS = 25000000 };
static inline int video_ahead_count(const char *e, int max_queue) {
    const int n = e ? atoi(e) : 1, most = max_queue - 2;
    if (n <= 0 || most < 1) return 0;
    const int want = n == 1 ? VIDEO_AHEAD_PICTURES : n;
    return want < most ? want : most;
}
/* 1 while the worker decodes the next submission now: the stream's end as soon as it is next, pictures queued or not
   (the last picture must get its flag before it goes out, see decode_pending), a picture while fewer than `ahead` wait.
   It never decodes into a queue that has its count, so nothing decoded is ever dropped for room */
static inline int video_ahead_decode(int has_next, int next_is_end, int queued, int ahead) {
    return has_next && (next_is_end || queued < ahead);
}
/* the catch-up's rule: a picture more than `late` behind the movie's clock (the picture at clock_pts was due at clock_ns) */
static inline int video_picture_late(int64_t pts, int64_t clock_pts, int64_t clock_ns, int64_t now, int64_t late) {
    return pts + late < clock_pts + (now - clock_ns);
}

typedef struct {
    /* ((Triforce) The decoder: ctx or mf, frame, sws, and out, the pictures of the submission being decoded. One thread
       at a time uses it, and it has no lock of its own: with a worker (decode ahead), the worker while `decoding` is set,
       d->lock not held, and a flush under d->lock once `decoding` is clear (ahead_stop); out is the worker's alone.
       Without a worker, whoever holds d->lock. ctx and mf themselves are set at the start and never change) */
    AVCodecContext *ctx;
    void *mf;                        /* (hookshot) an AV1 decoder on Media Foundation instead of ctx */
    AVPacket *pkt;
    AVFrame *frame;
    struct SwsContext *sws;
    int sws_w, sws_h, sws_fmt;
    Picture *out;                    /* (Triforce) pictures decoded, not in the queue yet (out_push, decode_next, the worker) */
    int nout, cap_out;
    /* (the buffers: the game's calls only, never the worker) */
    uint64_t slots[MAX_SLOTS];       /* registered pools (guest pointers), by buffer index */
    int busy[MAX_SLOTS];             /* acquired, not released */
    int64_t slot_pts[MAX_SLOTS];
    int slot_last[MAX_SLOTS];        /* the stream's last picture (the submission marked last, all decoded) */
    /* (from here on: under d->lock, the worker's reads and writes too) */
    Picture queue[MAX_QUEUE];
    int qhead, qn;
    int eos;                         /* the last submission is in and decoded: an empty queue is the end */
    int stopped;                     /* a Stop or Flush with nothing submitted since: no picture will come (dec_acquire) */
    Pending *phead, *ptail;          /* submissions not decoded yet, oldest first */
    int64_t submits, acquires;
    int clock_set;                   /* (hookshot) the movie's clock: the picture at clock_pts was due at clock_ns */
    int64_t clock_ns, clock_pts;
    int64_t last_pts;                /* the pts of the last picture handed out */
    int64_t held;                    /* (Triforce) acquires that showed the last picture again, the next one early (dec_acquire) */
    int shown_slot;                  /* (Triforce) 1 + the buffer the last picture handed out is in, 0 none yet */
    int64_t log_submits;             /* (HOS_VIDEO_LOG) submissions still to log, after a flush or the end */
    VideoMovie movie;                /* ((Triforce, 11-22, IO-32) this movie's pictures and decode time, for its line) */
    VideoPace pace;                  /* ((Triforce, 11-22, THREAD-82) the gap between its pictures and what a decode takes
                                        lately: the catch-up's bound (dec_acquire, video_catchup.h)) */
    int npending;                    /* ((Triforce, 11-22, IO-34) submissions in phead's list: with qn, what the input limit
                                        counts (video_input.h)) */
    uint64_t ready;                  /* ((Triforce, 11-22, IO-34) its "ready for a submission" event, a guest address: set,
                                        and clear from a refused submission until there is room again) */
    int ready_clear;                 /* (... whether it is clear now; changed only under the lock, with the event) */
    /* (Triforce) what the decoding cost since the last "video: ... pictures taken" line: submissions decoded, their time,
       the longest one, the longest time one acquire waited for its picture (for the worker; without one, decoding in the
       call, where the catch-up decodes several), pictures skipped, acquires that found their picture ready and that waited */
    int64_t st_since, st_taken, st_decoded, st_ns, st_max_ns, st_call_max_ns, st_skipped, st_ready, st_waited;
    /* (Triforce) decode ahead (decode_ahead_main). worker and ahead are set at the start and never change */
    HANDLE worker;                   /* the decoder's host thread; NULL: none (the switch, or no thread): decoded in the acquire */
    int ahead;                       /* the pictures it keeps decoded ahead */
    CONDITION_VARIABLE work;         /* the worker sleeps here: a submission, a picture taken, a flush and the close wake it */
    CONDITION_VARIABLE idle;         /* the game's calls wait here for the worker: woken when a decode ends, a picture is queued */
    int decoding, ending;            /* the worker is in the decoder (d->lock let go); and with the stream's end */
    int uncommitted;                 /* decoded pictures the worker has yet to queue (the queue was full) */
    int hold;                        /* flushes that wait for the decoder: no decode begins */
    int closing;                     /* the decoder is being finalized: the worker ends */
    uint32_t gen;                    /* counts the flushes: pictures of a decode begun before one are thrown away */
    SRWLOCK lock;
} Dec;

/* (hookshot) the host objects of the game's pool and decoder objects, by the guest object's address: kept here, not in
   the guest object (guest memory). Few at a time (a movie's decoder and its pools). */
typedef struct { uint64_t obj; uint32_t magic; void *p; } HostObj;
static HostObj *host_objs;
static size_t nhost_objs, cap_host_objs;
static SRWLOCK host_objs_lock = SRWLOCK_INIT;
static void *host_of(uint64_t obj, uint32_t magic) {
    void *p = NULL;
    if (!obj) return NULL;
    AcquireSRWLockShared(&host_objs_lock);
    for (size_t i = 0; i < nhost_objs; i++)
        if (host_objs[i].obj == obj && host_objs[i].magic == magic) p = host_objs[i].p;
    ReleaseSRWLockShared(&host_objs_lock);
    return p;
}
static void set_host(uint64_t obj, uint32_t magic, void *p) {
    if (!obj) return;
    AcquireSRWLockExclusive(&host_objs_lock);
    size_t i = 0;
    while (i < nhost_objs && host_objs[i].obj != obj) i++;
    if (!p) {
        if (i < nhost_objs) host_objs[i] = host_objs[--nhost_objs];
    } else {
        if (i == nhost_objs) {
            if (nhost_objs == cap_host_objs) {
                cap_host_objs = cap_host_objs ? cap_host_objs * 2 : 16;
                host_objs = (HostObj *)hos_xrealloc(host_objs, cap_host_objs * sizeof *host_objs);   /* ((Triforce, OS-04) host_alloc.h) */
                if (!host_objs) hos_fatal(NULL, "video: out of memory");
            }
            nhost_objs++;
        }
        host_objs[i] = (HostObj){obj, magic, p};
    }
    ReleaseSRWLockExclusive(&host_objs_lock);
}

/* ---- the service ---- */
HLE(_ZN2nn5codec5video10InitializeEv) {
    static int logged;
    if (!logged++) hos_log("video: nn::codec::video on libavcodec");
    RET(0);
}
HLE(_ZN2nn5codec5video8FinalizeEv) { RET(0); }

/* ---- image pools ---- */
/* MakeDecodeImagePreference(u16 w, u16 h, OutputFormat, TilingMode) -> the preference (returned through x8) */
HLE(_ZN2nn5codec25MakeDecodeImagePreferenceEttNS0_24VideoDecoderOutputFormatENS0_15ImageTilingModeE) {
    const uint64_t out = c->x[8];
    Pref p = {PREF_MAGIC, (uint16_t)ARG(0), (uint16_t)ARG(1), (uint32_t)ARG(2), (uint32_t)ARG(3)};
    if (out) memcpy(GP(out), &p, sizeof p);
    RET(out);
}
/* CalculateDecoderImagePoolBuffer(u64* size, u64* alignment, Preference const&, u32 count) */
HLE(_ZN2nn5codec31CalculateDecoderImagePoolBufferEPmS1_RKNS0_27VideoDecoderImagePreferenceEj) {
    const Pref *p = (const Pref *)GP(ARG(2));
    const uint64_t one = p->magic == PREF_MAGIC ? (uint64_t)p->w * p->h * 4 : 0x400000;
    if (ARG(0)) G64(ARG(0)) = ((one * (uint32_t)ARG(3)) + 0xFFF) & ~0xFFFull;
    if (ARG(1)) G64(ARG(1)) = 0x1000;
    RET(0);
}
/* InitializeDecoderImagePool(pool, void* memory, size, Preference const&, u32 count) */
HLE(_ZN2nn5codec26InitializeDecoderImagePoolEPNS0_25VideoDecoderImagePoolTypeEPvmRKNS0_27VideoDecoderImagePreferenceEj) {
    const Pref *p = (const Pref *)GP(ARG(3));
    Pool *o = (Pool *)hos_xcalloc(1, sizeof *o);   /* ((Triforce, OS-04) host_alloc.h) */
    if (!o) hos_fatal(NULL, "video: out of memory for an image pool");
    o->w = p->magic == PREF_MAGIC && p->w ? p->w : 1280, o->h = p->magic == PREF_MAGIC && p->h ? p->h : 720;
    o->format = p->magic == PREF_MAGIC ? (int)p->format : 2;
    o->count = (int)ARG(4) > 0 ? (int)ARG(4) : 1;
    o->rgba = (uint8_t *)calloc((size_t)o->count, (size_t)o->w * o->h * 4);
    /* (hookshot, issue 342: an allocation that failed went on as a NULL picture, and the movie thread read address 0) */
    o->nv12 = (uint8_t *)calloc((size_t)o->count, (size_t)o->w * o->h * 3 / 2);
    /* (hookshot) video black, not zeros. A buffer the game takes before the decoder's first picture is shown as it is
       (dec_acquire: "nothing decoded, the buffer again", up to ~100 ms into a movie's start), and NV12 zeros are bright
       green (luma 0 with no chroma): one green frame at each scene change that opens a movie. Luma 16, chroma 128 is
       black; the RGBA opaque black */
    if (o->nv12) {
        for (int i = 0; i < o->count; i++) {
            uint8_t *img = o->nv12 + (size_t)i * o->w * o->h * 3 / 2;
            memset(img, 0x10, (size_t)o->w * o->h);
            memset(img + (size_t)o->w * o->h, 0x80, (size_t)o->w * o->h / 2);
        }
    }
    if (o->rgba)
        for (size_t k = 3; k < (size_t)o->count * o->w * o->h * 4; k += 4) o->rgba[k] = 0xff;
    o->mem = ARG(1), o->mem_size = ARG(2);
    if (video_log())
        hos_log("video: image pool %#llx: %dx%d format %d, %d images, memory %#llx+%#llx", (unsigned long long)ARG(0),
                o->w, o->h, o->format, o->count, (unsigned long long)o->mem, (unsigned long long)o->mem_size);
    set_host(ARG(0), POOL_MAGIC, o);
    RET(0);
}
HLE(_ZN2nn5codec24FinalizeDecoderImagePoolEPNS0_25VideoDecoderImagePoolTypeE) {
    Pool *o = (Pool *)host_of(ARG(0), POOL_MAGIC);
    if (o && o->sws) sws_freeContext(o->sws);
    if (o) free(o->rgba), free(o->nv12), free(o);
    set_host(ARG(0), POOL_MAGIC, NULL);
}
/* (hookshot) the pool's picture as RGBA, from its NV12, if it was not made yet. Each 1080p frame of OoT's movies was
   converted on the movie thread, in plain C, though OoT reads only the NV12: nearly half that thread's time, which put the
   picture behind the sound */
static SRWLOCK pool_rgba_lock = SRWLOCK_INIT;
static void pool_rgba(Pool *o) {
    AcquireSRWLockExclusive(&pool_rgba_lock);
    if (o->rgba_stale && o->rgba && o->nv12) {
        if (!o->sws)
            o->sws = sws_getContext(o->w, o->h, AV_PIX_FMT_NV12, o->w, o->h, AV_PIX_FMT_RGBA, SWS_BILINEAR, NULL, NULL, NULL);
        const uint8_t *src[4] = {o->nv12, o->nv12 + (size_t)o->w * o->h, NULL, NULL};
        const int src_stride[4] = {o->w, o->w, 0, 0};
        uint8_t *dst[4] = {o->rgba, NULL, NULL, NULL};
        int dst_stride[4] = {o->w * 4, 0, 0, 0};
        if (o->sws) sws_scale(o->sws, src, src_stride, 0, o->h, dst, dst_stride);
        o->rgba_stale = 0;
    }
    ReleaseSRWLockExclusive(&pool_rgba_lock);
}
/* ReadDecoderOutputImageRgba(pool, u32 index, u16 x, u16 y, u16 w, u16 h, void* dst, size_t stride, size_t size) */
HLE(_ZN2nn5codec26ReadDecoderOutputImageRgbaEPKNS0_25VideoDecoderImagePoolTypeEjttttPvmm) {
    Pool *o = (Pool *)host_of(ARG(0), POOL_MAGIC);
    const uint32_t i = (uint32_t)ARG(1), x = (uint16_t)ARG(2), y = (uint16_t)ARG(3), w = (uint16_t)ARG(4), h = (uint16_t)ARG(5);
    const uint64_t dst = ARG(6), stride = ARG(7) ? ARG(7) : (uint64_t)w * 4;
    {   /* (hookshot, HOS_VIDEO_LOG) the first reads, with where they go */
        static volatile LONG n;
        if (video_log() && InterlockedIncrement(&n) <= 4)
            hos_log("video: ReadDecoderOutputImageRgba(pool %s, index %u, %u,%u %ux%u, dst %#llx stride %llu)",
                    o ? "ok" : "unknown", i, x, y, w, h, (unsigned long long)dst, (unsigned long long)stride);
    }
    if (!o || !o->rgba || i >= (uint32_t)o->count || !dst || x >= (uint32_t)o->w) { RET(0); return; }
    o->read_by_api = 1;
    if (i == 0 && o->rgba_stale) pool_rgba(o);
    const uint8_t *src = o->rgba + (size_t)i * o->w * o->h * 4;
    const uint32_t cw = x + w <= (uint32_t)o->w ? w : o->w - x;
    for (uint32_t r = 0; r < h && y + r < (uint32_t)o->h; r++) {
        void *row = hos_guest_range(dst + r * stride, (size_t)cw * 4);   /* (hookshot: only into guest memory) */
        if (row) memcpy(row, src + ((size_t)(y + r) * o->w + x) * 4, (size_t)cw * 4);
    }
    HOS_WRITTEN(GP(dst), (size_t)(h ? h - 1 : 0) * stride + (size_t)cw * 4);   /* (the game may give it to the GPU) */
    RET(0);
}
/* ReadDecoderOutputImageNv12(pool, u32 index, u16 x, u16 y, u16 w, u16 h, void* y_dst, size_t y_stride, [stack:]
   size_t y_size, void* uv_dst, size_t uv_stride, size_t uv_size) */
HLE(_ZN2nn5codec26ReadDecoderOutputImageNv12EPKNS0_25VideoDecoderImagePoolTypeEjttttPvmmS4_mm) {
    Pool *o = (Pool *)host_of(ARG(0), POOL_MAGIC);
    const uint32_t i = (uint32_t)ARG(1), x = (uint16_t)ARG(2), y = (uint16_t)ARG(3), w = (uint16_t)ARG(4), h = (uint16_t)ARG(5);
    const uint64_t ydst = ARG(6), ystride = ARG(7) ? ARG(7) : w;
    const uint64_t uvdst = G64(c->x[31] + 8), uvstride = G64(c->x[31] + 16) ? G64(c->x[31] + 16) : w;
    {   /* (HOS_VIDEO_LOG) each new destination, with the pool and image */
        static uint64_t seen[32];
        static volatile LONG nseen;
        int k;
        for (k = 0; k < nseen && seen[k] != ydst; k++) {}
        if (video_log() && k == nseen && nseen < 32) {
            seen[InterlockedIncrement(&nseen) - 1] = ydst;
            hos_log("video: ReadDecoderOutputImageNv12(pool %#llx %s, index %u, %u,%u %ux%u, y %#llx/%llu, uv %#llx/%llu) "
                    "lr %#llx", (unsigned long long)ARG(0), o ? "ok" : "unknown", i, x, y, w, h, (unsigned long long)ydst,
                    (unsigned long long)ystride, (unsigned long long)uvdst, (unsigned long long)uvstride,
                    (unsigned long long)c->x[30]);
        }
    }
    /* (hookshot) and no NV12 when its allocation failed: o->nv12 + offset was then any host address, copied to the game */
    if (!o || !o->nv12 || i >= (uint32_t)o->count || x >= (uint32_t)o->w) { RET(0); return; }
    o->read_by_api = 1;
    const uint8_t *yp = o->nv12 + (size_t)i * o->w * o->h * 3 / 2, *uvp = yp + (size_t)o->w * o->h;
    const uint32_t cw = x + w <= (uint32_t)o->w ? w : o->w - x;
    for (uint32_t r = 0; ydst && r < h && y + r < (uint32_t)o->h; r++) {
        void *row = hos_guest_range(ydst + r * ystride, cw);   /* (hookshot: only into guest memory) */
        if (row) memcpy(row, yp + (size_t)(y + r) * o->w + x, cw);
    }
    for (uint32_t r = 0; uvdst && r < h / 2 && y / 2 + r < (uint32_t)o->h / 2; r++) {
        void *row = hos_guest_range(uvdst + r * uvstride, cw);
        if (row) memcpy(row, uvp + (size_t)(y / 2 + r) * o->w + (x & ~1u), cw);
    }
    if (ydst) HOS_WRITTEN(GP(ydst), (size_t)(h ? h - 1 : 0) * ystride + cw);
    if (uvdst) HOS_WRITTEN(GP(uvdst), (size_t)(h / 2 ? h / 2 - 1 : 0) * uvstride + cw);
    RET(0);
}

/* ---- decoders ---- */
static void ahead_start(Dec *d);
static void ahead_close(Dec *d);
static void dec_init_sized(Ctx *c, enum AVCodecID id, const char *what, int w, int h);
static void dec_init(Ctx *c, enum AVCodecID id, const char *what) { dec_init_sized(c, id, what, 0, 0); }
#ifdef _WIN32
static const char *av1_first(void) {   /* ((Triforce, 11-22, IO-32) HOS_AV1, read once: "mf" puts Media Foundation first) */
    static const char *value;
    static int read;
    if (!read) value = getenv("HOS_AV1"), read = 1;
    return value;
}
#endif
/* ((Triforce, 11-22, the performance audit's IO-34, after Source A's) The input limit (video_input.h): the decoder
   refuses a submission while this many wait, not decoded yet or decoded and not taken. Every submission was taken
   before, and the game submits a whole movie at once on the thread that also takes the pictures: the pictures that
   came due while it submitted were skipped by the catch-up, a stutter at each movie's start.
   HOS_VIDEO_INPUT_LIMIT=<n>, read once: that many instead of 16; 0: none, as before) */
static int input_limit(void) {
    static int limit = -1;
    if (limit < 0) limit = video_input_limit(getenv("HOS_VIDEO_INPUT_LIMIT"));
    return limit;
}
static int input_full(const Dec *d) { return video_input_full(input_limit(), d->npending, d->qn); }
/* (under d->lock, wherever the count went down) room again: the event a refused submission cleared is set */
static void input_room(Dec *d) {
    if (d->ready_clear && !input_full(d)) {
        d->ready_clear = 0;
        hos_system_event_signal_held(d->ready);
    }
}
/* a decoder's own ready event, set: one for all decoders could not be clear for the full one alone. Never freed, as
   the one event before it (64 bytes of the system region a decoder) */
static uint64_t ready_new(void) {
    const uint64_t event = hos_sys_alloc(0x40, 16);
    hos_system_event_init(event, 0);
    hos_system_event_signal(event);
    return event;
}
static void dec_init_sized(Ctx *c, enum AVCodecID id, const char *what, int w, int h) {
    const AVCodec *codec = NULL;
#ifndef _WIN32   /* (linux) FFmpeg's own AV1 decoder needs a hardware context, and there is no Media Foundation to fall
                    back on: dav1d, else libaom, by name */
    if (id == AV_CODEC_ID_AV1) codec = avcodec_find_decoder_by_name("libdav1d");
    if (!codec && id == AV_CODEC_ID_AV1) codec = avcodec_find_decoder_by_name("libaom-av1");
#endif
    Dec *d = (Dec *)calloc(1, sizeof *d);
    InitializeSRWLock(&d->lock);
#ifdef _WIN32   /* (Triforce) AV1: dav1d, else Windows' decoder; never FFmpeg's own, which needs a hardware context.
                   ((Triforce, 11-22, IO-32) It was Windows' decoder first: video_av1.h has the rule and HOS_AV1=mf the old
                   order. Media Foundation is still opened below when libdav1d is there and does not open) */
    if (id == AV_CODEC_ID_AV1) {
        codec = avcodec_find_decoder_by_name("libdav1d");
        if (video_av1_mf_first(av1_first(), codec != NULL)) d->mf = mf_av1_open(w, h, 0);
        if (d->mf) codec = NULL;
    } else
#endif
    if (!codec) codec = avcodec_find_decoder(id);
    if (codec) {
        d->ctx = avcodec_alloc_context3(codec);
        d->ctx->thread_count = id == AV_CODEC_ID_AV1 ? 4 : 2;   /* (1080p AV1 in software) */
        if (avcodec_open2(d->ctx, codec, NULL) < 0) avcodec_free_context(&d->ctx);
    }
    if (!d->ctx && !d->mf && id == AV_CODEC_ID_AV1) d->mf = mf_av1_open(w, h, 1);   /* (and its notice when there is none) */
#ifdef _WIN32
    if (!d->ctx && !d->mf && id == AV_CODEC_ID_AV1) {   /* (issue 380: no AV1 decoder in Windows: the movies were black, with sound) */
        static volatile LONG told;
        if (!InterlockedExchange(&told, 1)) {
            hos_log("video: no AV1 decoder: install Microsoft's free AV1 Video Extension for the movies");
            if (!getenv("HOS_HEADLESS") && !getenv("HOOKSHOT_NO_AV1_NOTICE"))
                CreateThread(NULL, 0, av1_notice, NULL, 0, NULL);
        }
    }
#endif
    d->pkt = av_packet_alloc();
    d->frame = av_frame_alloc();
    d->ready = ready_new();   /* ((Triforce, 11-22, IO-34) before the game can ask for it or submit) */
    if (d->ctx || d->mf) ahead_start(d);   /* ((Triforce) before the game can find the decoder: no call sees it change) */
    set_host(ARG(0), DEC_MAGIC, d);
    static int logged;
    if (logged++ < 4)
        hos_log("video: %s decoder %s%s (%dx%d)%s", what, d->ctx ? "ready: " : d->mf ? "ready on Media Foundation" :
                "not available in this FFmpeg", d->ctx ? d->ctx->codec->name : "", w, h,
                d->worker ? ", its pictures decoded ahead by a host thread (HOS_VIDEO_DECODE_AHEAD)" : "");
    RET(0);
}
static void picture_free(Picture *p) {
    free(p->rgba), free(p->nv12);
    memset(p, 0, sizeof *p);
}
static void pending_free(Dec *d) {
    while (d->phead) {
        Pending *n = d->phead;
        d->phead = n->next;
        av_packet_free(&n->pkt);
        free(n);
    }
    d->ptail = NULL;
    d->npending = 0;
}
/* ((Triforce, 11-22, the performance audit's IO-32, after Source A's) The movie's line, once, and its counts from zero
   for the next movie: at a Stop, a Flush and the decoder's end (video_movie.h) */
static void movie_end(Dec *d) {
    char line[280];
    if (video_movie_line(&d->movie, d->ctx ? d->ctx->codec->name : "Media Foundation", video_pace_spacing(&d->pace), line,
                         sizeof line))
        hos_log("video: %s", line);
    if (d->held)
        hos_log("video: %lld times the last picture was shown again, the next one ahead of the movie's clock", (long long)d->held);
    d->held = 0, d->shown_slot = 0;   /* (the next movie's first picture is never held: dec_acquire) */
    memset(&d->movie, 0, sizeof d->movie);
    memset(&d->pace, 0, sizeof d->pace);   /* ((Triforce, 11-22, THREAD-82) the next movie's gap and decode time are its own) */
}
static void dec_finalize(Ctx *c) {
    Dec *d = (Dec *)host_of(ARG(0), DEC_MAGIC);
    if (!d) return;
    set_host(ARG(0), DEC_MAGIC, NULL);   /* ((Triforce) first: no later call finds the decoder while its worker is waited for) */
    ahead_close(d);                      /* (the worker out of the decoder and ended, before any of it is freed) */
    movie_end(d);
    /* ((Triforce, 11-22, IO-34) its ready event is left set: a thread that still waits for it is not left waiting. No
       lock: nothing else has this decoder any more) */
    if (d->ready_clear) hos_system_event_signal(d->ready);
    pending_free(d);
    for (int i = 0; i < d->qn; i++) picture_free(&d->queue[(d->qhead + i) % MAX_QUEUE]);
    for (int i = 0; i < d->nout; i++) picture_free(&d->out[i]);
    free(d->out);
    if (d->sws) sws_freeContext(d->sws);
    avcodec_free_context(&d->ctx);
    mf_av1_close(d->mf);
    av_packet_free(&d->pkt);
    av_frame_free(&d->frame);
    free(d);
}
static int rgba_eager(void) {   /* ((Triforce, 11-22, IO-36) HOS_VIDEO_RGBA=1, read once: planar pictures made RGBA at once) */
    static int on = -1;
    if (on < 0) on = getenv("HOS_VIDEO_RGBA") != NULL && atoi(getenv("HOS_VIDEO_RGBA")) != 0;
    return on;
}
/* ((Triforce) a decoded picture kept for the queue, in the decoding thread's own list (see Dec): no lock, and not the
   queue, which the game's calls read meanwhile. 0: no memory for the list, the picture is freed) */
static int out_push(Dec *d, Picture *p) {
    if (d->nout == d->cap_out) {
        const int cap = d->cap_out ? d->cap_out * 2 : 4;
        Picture *more = (Picture *)realloc(d->out, (size_t)cap * sizeof *more);
        if (!more) {
            picture_free(p);
            return 0;
        }
        d->out = more, d->cap_out = cap;
    }
    d->out[d->nout++] = *p;
    return 1;
}
/* ((Triforce) a decoded picture into the queue, d->lock held. Without a worker the oldest is dropped when the reader falls
   behind, as before; the worker never comes here with a full queue: it waits for room, decode_ahead_main) */
static void queue_push(Dec *d, const Picture *p) {
    if (d->qn == MAX_QUEUE) {
        picture_free(&d->queue[d->qhead]);
        d->qhead = (d->qhead + 1) % MAX_QUEUE, d->qn--;
    }
    d->queue[(d->qhead + d->qn) % MAX_QUEUE] = *p;
    d->qn++;
}
/* a decoded frame as RGBA and NV12, for the queue (out_push: this runs on the thread that decodes, which with a worker
   does not hold d->lock; it touches the decoder alone) */
/* ((Triforce, 11-22, the performance audit's IO-36, after Source A's) As NV12 alone for libdav1d's planar 4:2:0 too, as
   Media Foundation's NV12 already was: no swscale context, no RGBA buffer and no conversion, the pool making the RGBA
   only if it is read (pool_rgba; dec_acquire copies no RGBA rows for such a picture). Each 1080p picture was converted
   on the movie thread for a game that reads only the NV12. The NV12 buffer is zeroed only where a copy leaves bytes
   out, and U and V are interleaved 16 pairs a step (video_nv12.h). HOS_VIDEO_RGBA=1: the RGBA of every planar picture,
   as before) */
static void queue_frame(Dec *d, const AVFrame *f) {
    const int w = f->width, h = f->height;
    if (w <= 0 || h <= 0) return;
    const int planar = f->format == AV_PIX_FMT_YUV420P || f->format == AV_PIX_FMT_YUVA420P;
    const int lazy = video_rgba_lazy(rgba_eager(), f->format == AV_PIX_FMT_NV12, f->format == AV_PIX_FMT_YUV420P);
    if (!lazy && (!d->sws || d->sws_w != w || d->sws_h != h || d->sws_fmt != f->format)) {
        if (d->sws) sws_freeContext(d->sws);
        d->sws = sws_getContext(w, h, (enum AVPixelFormat)f->format, w, h, AV_PIX_FMT_RGBA, SWS_BILINEAR, NULL, NULL, NULL);
        d->sws_w = w, d->sws_h = h, d->sws_fmt = f->format;
    }
    Picture p = {0};
    p.w = w, p.h = h, p.pts = f->pts;
    const int nv12 = f->format == AV_PIX_FMT_NV12;   /* (hookshot: Media Foundation's pictures, kept as NV12 alone) */
    p.rgba = lazy ? NULL : (uint8_t *)malloc((size_t)w * h * 4);
    p.nv12 = (uint8_t *)malloc((size_t)w * h * 3 / 2);
    if (!p.nv12 || (!lazy && !p.rgba)) {   /* (out of memory: this frame is dropped, not written through NULL; issue 342) */
        static volatile LONG told;
        if (InterlockedIncrement(&told) <= 4) hos_log("video: no memory for a %dx%d frame: dropped", w, h);
        free(p.rgba), free(p.nv12);
        return;
    }
    if (video_nv12_zero(w, h, nv12 || planar)) memset(p.nv12, 0, (size_t)w * h * 3 / 2);
    uint8_t *dst[4] = {p.rgba, NULL, NULL, NULL};
    int dst_stride[4] = {w * 4, 0, 0, 0};
    if (d->sws && p.rgba) sws_scale(d->sws, (const uint8_t *const *)f->data, f->linesize, 0, h, dst, dst_stride);
    if (nv12) {
        for (int y = 0; y < h; y++) memcpy(p.nv12 + (size_t)y * w, f->data[0] + (size_t)y * f->linesize[0], (size_t)w);
        for (int y = 0; y < h / 2; y++)
            memcpy(p.nv12 + (size_t)w * h + (size_t)y * w, f->data[1] + (size_t)y * f->linesize[1], (size_t)w);
    } else if (planar) {   /* (planar 4:2:0 -> NV12) */
        for (int y = 0; y < h; y++) memcpy(p.nv12 + (size_t)y * w, f->data[0] + (size_t)y * f->linesize[0], (size_t)w);
        uint8_t *uv = p.nv12 + (size_t)w * h;
        for (int y = 0; y < h / 2; y++)
            video_uv_interleave(uv + (size_t)y * w, f->data[1] + (size_t)y * f->linesize[1],
                                f->data[2] + (size_t)y * f->linesize[2], w / 2);
    }
    if (!out_push(d, &p)) hos_log("video: no memory to keep a %dx%d frame: dropped", w, h);
}
static void mf_picture(void *user, const uint8_t *y, const uint8_t *uv, int w, int h, int stride, int64_t pts) {
    AVFrame f;
    memset(&f, 0, sizeof f);
    f.width = w, f.height = h, f.format = AV_PIX_FMT_NV12, f.pts = pts;
    f.data[0] = (uint8_t *)y, f.data[1] = (uint8_t *)uv;
    f.linesize[0] = f.linesize[1] = stride;
    queue_frame((Dec *)user, &f);
}
static void drain(Dec *d) {
    while (avcodec_receive_frame(d->ctx, d->frame) == 0) {
        queue_frame(d, d->frame);
        av_frame_unref(d->frame);
    }
}
/* the oldest submissions decoded until a picture comes out (or none are left). The stream's end is taken as soon as
   it is next, pictures queued or not: the last picture decoded must carry the last flag, as the hardware's does. Media
   Foundation's decoder holds nothing back, so waiting for an empty queue gave the flag only to a buffer handed out
   again, with an older picture's pts, after the real last one went out unmarked */
static void decode_next(Dec *d);
static void decode_pending(Dec *d) {
    while (d->phead && (!d->qn || !d->phead->pkt)) decode_next(d);
}
/* (d->lock held) the oldest submission off the list; data after the end starts a stream again */
static Pending *pending_pop(Dec *d) {
    Pending *n = d->phead;
    d->phead = n->next;
    if (!d->phead) d->ptail = NULL;
    d->npending--;   /* ((Triforce, 11-22, IO-34) no longer waiting to be decoded) */
    if (n->pkt) d->eos = 0;
    return n;
}
/* ((Triforce) one submission through the decoder, its pictures into d->out (mf_picture, drain: queue_frame), and the
   submission freed. For the thread that has the decoder (see Dec): the worker comes here without d->lock, so nothing
   under that lock is read or written here, and no guest memory (the submission's data was copied by dec_submit)) */
static void decode_one(Dec *d, Pending *n) {
    if (d->mf) {   /* (hookshot) */
        if (n->pkt) mf_av1_decode(d->mf, n->pkt->data, (size_t)n->pkt->size, n->pkt->pts, mf_picture, d);
        else mf_av1_decode(d->mf, NULL, 0, 0, mf_picture, d);
    } else if (n->pkt) {
        if (avcodec_send_packet(d->ctx, n->pkt) == AVERROR(EAGAIN)) {   /* (full: its pictures out first) */
            drain(d);
            avcodec_send_packet(d->ctx, n->pkt);
        }
        drain(d);
    } else {   /* (the end: the rest out) */
        avcodec_send_packet(d->ctx, NULL);
        drain(d);
        avcodec_flush_buffers(d->ctx);   /* (a stream after it starts again) */
    }
    av_packet_free(&n->pkt);
    free(n);
}
/* (d->lock held) after decode_one: its time counted; at the stream's end the last picture marked, the last one this
   submission gave (d->out, queued next) or else the last one queued.
   ((Triforce, 11-22) The movie's own counts (v0.7.0's IO-32 line and THREAD-82 pace) are taken here, under the lock, from
   the pictures in d->out and their times: queue_frame, where v0.7.0 counted them, runs on the worker without the lock.
   live 0: a decode a flush overtook, of a movie whose line is already out: not counted into the next one) */
static void decode_done(Dec *d, int end, int64_t ns, int live) {
    d->st_decoded++, d->st_ns += ns;
    if (ns > d->st_max_ns) d->st_max_ns = ns;
    if (live) {
        video_movie_decoded(&d->movie, ns);
        for (int i = 0; i < d->nout; i++) d->movie.pictures++, video_pace_picture(&d->pace, d->out[i].pts);
        /* ((Triforce, 11-22, THREAD-82) and what a decode that gives a picture takes lately, for the catch-up's bound) */
        if (d->nout) video_pace_decoded(&d->pace, ns);
    }
    if (end) {
        d->eos = 1;
        d->log_submits = 8;   /* (data after the end: a restart, worth seeing) */
        if (d->nout) d->out[d->nout - 1].last = 1;
        else if (d->qn) d->queue[(d->qhead + d->qn - 1) % MAX_QUEUE].last = 1;
    }
}
/* one submission decoded in the caller's thread, d->lock held all through (no worker): its pictures into the queue, if any */
static void decode_next(Dec *d) {
    if (d->phead) {
        const int64_t t0 = hos_now_ns();
        Pending *n = pending_pop(d);
        const int end = !n->pkt;
        decode_one(d, n);
        decode_done(d, end, hos_now_ns() - t0, 1);
        for (int i = 0; i < d->nout; i++) queue_push(d, &d->out[i]);
        d->nout = 0;
    }
}
static void pending_push(Dec *d, AVPacket *pkt) {
    Pending *n = (Pending *)calloc(1, sizeof *n);
    n->pkt = pkt;
    if (d->ptail) d->ptail->next = n;
    else d->phead = n;
    d->ptail = n;
    d->npending++;
}

/* ---- decode ahead ---- */
/* (Triforce, the AMD limits work) The pictures were decoded in the game's Acquire call: 3-5 ms each for the title screen's
   1080p AV1 movie in its quiet parts, 6-13 ms in busy ones, single ones 80-200 ms, and after a long frame several in a row
   (the catch-up: one call decoded for 728 ms, and 47-250 of every ~650 pictures were thrown away to keep up with the
   sound). Giving the virtual core up for the call (dec_acquire, HOS_VIDEO_KEEP_CORE) ended the sound's stutter; the movie still stuttered
   wherever a scene loads over it. Now each decoder has a host thread of its own (no guest thread: it holds no virtual
   core, touches no guest memory, runs at normal priority) that decodes the submissions ahead of the game and keeps
   `ahead` pictures in the queue (video_ahead_count), so an acquire takes a picture that is there.

   The locking. d->lock guards the lists, the queue and the counts, and is never held across a decode: the worker takes a
   submission off the list under it, sets `decoding`, lets it go, decodes into its own list (d->out), takes it again,
   clears `decoding` and queues the pictures. So a submit, an acquire, a flush wait for the lock no longer than a list
   operation. The decoder itself has no lock: it is the worker's while `decoding` is set. A flush needs it too
   (avcodec_flush_buffers, mf_av1_flush): ahead_stop counts the flush (gen: what a decode begun before it gives is thrown
   away, also by a worker that waits for room in the queue), holds new decodes off (hold) and waits on `idle` until
   `decoding` is clear; ahead_go lets the worker on. The close (ahead_close) sets `closing` and waits for the thread to
   end before anything is freed. The worker sleeps on `work` with nothing to decode or the queue at its count, and with a
   full queue (MAX_QUEUE: a submission that gave several pictures) it waits for room: it never drops a picture.

   HOS_VIDEO_DECODE_AHEAD=0: no worker, decoded in the acquire as before; =<2..14>: that many pictures ahead (6) */
static int decode_ahead(void) {
    static int n = -1;
    if (n < 0) n = video_ahead_count(getenv("HOS_VIDEO_DECODE_AHEAD"), MAX_QUEUE);
    return n;
}
/* (d->lock held) 1 while the last picture queued may yet turn out to be the stream's last: the stream's end is in the
   decoder, or is next with nothing between that picture and it. Such a picture does not go out before the worker has
   marked it (the rule above decode_pending); the end is decoded as soon as it is next, so this is short */
static int tail_unsettled(const Dec *d) {
    return d->ending || (!d->decoding && !d->uncommitted && d->phead && !d->phead->pkt);
}
static DWORD WINAPI decode_ahead_main(LPVOID arg) {
    Dec *d = (Dec *)arg;
    hos_host_thread_register_self("video decode ahead");
    AcquireSRWLockExclusive(&d->lock);
    while (!d->closing) {
        if (d->hold || !video_ahead_decode(d->phead != NULL, d->phead && !d->phead->pkt, d->qn, d->ahead)) {
            SleepConditionVariableSRW(&d->work, &d->lock, INFINITE, 0);
            continue;
        }
        Pending *n = pending_pop(d);
        const int end = !n->pkt;
        const uint32_t gen = d->gen;
        d->decoding = 1, d->ending = end;
        ReleaseSRWLockExclusive(&d->lock);
        const int64_t t0 = hos_now_ns();
        decode_one(d, n);   /* (the decoder is this thread's; no call of the game waits for this) */
        const int64_t ns = hos_now_ns() - t0;
        AcquireSRWLockExclusive(&d->lock);
        decode_done(d, end && gen == d->gen, ns, gen == d->gen);   /* (after a flush it was the end of a stream that is gone) */
        /* ((Triforce, 11-22, v0.7.0's IO-34) the submission left the list: the ready event a refused one cleared is set
           again from here too, not only at the game's next call (hos_system_event_signal_held takes no checkpoint) */
        input_room(d);
        d->decoding = d->ending = 0;
        d->uncommitted = d->nout;
        WakeAllConditionVariable(&d->idle);   /* (a flush that waits for the decoder; an acquire that waits for the end) */
        int i = 0;
        while (i < d->nout && gen == d->gen && !d->closing) {
            if (d->qn == MAX_QUEUE) {   /* (full: the oldest is not dropped; the next acquire makes room and wakes this) */
                SleepConditionVariableSRW(&d->work, &d->lock, INFINITE, 0);
                continue;
            }
            queue_push(d, &d->out[i++]);
            d->uncommitted--;
            WakeAllConditionVariable(&d->idle);   /* (an acquire that waits for a picture) */
        }
        const int dropped = i < d->nout;
        for (; i < d->nout; i++) picture_free(&d->out[i]);   /* (a flush, the close: pictures of the stream before it) */
        d->nout = d->uncommitted = 0;
        /* (an acquire that counted on those pictures: woken, not left to its 2 ms look) */
        if (dropped) WakeAllConditionVariable(&d->idle);
    }
    ReleaseSRWLockExclusive(&d->lock);
    return 0;
}
/* the worker started, before the game has the decoder (dec_init_sized). None with the switch off, or when the thread
   cannot be made: d->worker stays NULL for the decoder's life and the acquire decodes */
static void ahead_start(Dec *d) {
    InitializeConditionVariable(&d->work);
    InitializeConditionVariable(&d->idle);
    d->ahead = decode_ahead();
    if (!d->ahead) return;
    d->worker = CreateThread(NULL, 0, decode_ahead_main, d, 0, NULL);
    if (!d->worker) hos_log("video: no thread to decode a movie's pictures ahead: they are decoded in the game's calls");
    /* (placed as the game's threads are: the decoding ran on the movie's game thread before, off the core kept for the
       replay; left where Windows puts it, a busy decode could sit on that core. HOS_PIN names it "video decode ahead") */
    else hos_thread_pin(d->worker, "video decode ahead");
}
/* the worker ended and waited for (the close, no other call has the decoder): it is in the decoder for one submission at
   most, and that may take 100 ms and more, so not on a virtual core */
static void ahead_close(Dec *d) {
    if (!d->worker) return;
    AcquireSRWLockExclusive(&d->lock);
    d->closing = 1;
    WakeAllConditionVariable(&d->work);
    ReleaseSRWLockExclusive(&d->lock);
    const int away = hos_vcore_away();
    WaitForSingleObject(d->worker, INFINITE);
    if (away) hos_vcore_back();
    CloseHandle(d->worker);
    d->worker = NULL;
}
/* (d->lock held, let go while it waits) the decoder taken from the worker for a flush, and given back. hos_cv_sleep
   gives the caller's virtual core up for the wait; it may let the lock go once more after `decoding` is clear, and
   `hold` keeps the worker out of the decoder then */
static void ahead_stop(Dec *d) {
    if (!d->worker) return;
    d->gen++, d->hold++;
    WakeAllConditionVariable(&d->work);   /* (a worker that waits for room: its pictures are of the stream before) */
    while (d->decoding) hos_cv_sleep(&d->idle, &d->lock, 20);
}
static void ahead_go(Dec *d) {
    if (!d->worker) return;
    d->hold--;
    WakeAllConditionVariable(&d->work);
    WakeAllConditionVariable(&d->idle);   /* (an acquire that waited for what the flush threw away) */
}
/* (d->lock held, let go while it waits) What decode_pending and the wait after it give an acquire, from the worker: it
   comes back with a picture queued whose last flag is settled, or with none when none will come: at the stream's end,
   or after ~100 ms with nothing submitted (as before: the buffer goes out as it was). While the worker has something to
   decode or to queue the wait goes on, as the acquire's own decoding did: the game is never handed an old buffer for a
   picture that is on its way. The time waited for the worker (ns) comes back, for the pictures-taken line; 0 is the
   rule: the picture was there */
static int64_t ahead_wait(Dec *d) {
    const int64_t idle_until = hos_now_ns() + 100000000;
    int64_t waited = 0;
    for (;;) {
        if (d->qn > 1 || (d->qn == 1 && !tail_unsettled(d))) break;
        const int coming = d->qn || d->phead || d->decoding || d->uncommitted;
        const int64_t t0 = hos_now_ns();
        if (!coming && (d->eos || d->stopped || t0 >= idle_until)) break;   /* (stopped: v0.7.0's rule, no wait after a Stop) */
        WakeAllConditionVariable(&d->work);
        hos_cv_sleep(&d->idle, &d->lock, 2);
        if (coming) waited += hos_now_ns() - t0;
    }
    return waited;
}
/* SubmitXDecoderInputBuffer(u64* id, decoder, data, size, TimeSpan pts, bool last): kept, decoded a few pictures ahead
   of the acquires by the worker, or without one when a picture is acquired (the library submits a whole movie at once:
   its pictures decoded then would not fit any queue) */
static volatile LONG64 submissions;

/* (hookshot) A buffer handed out with nothing decoded into it, by a decoder with nothing left to decode, gets a sync
   handle that is not reached until something is submitted again (anywhere: the count is global). Every other buffer's
   is 0, reached. The hardware's is a fence the decoder signals once the picture is in the buffer, so an idle decoder's
   never is; the movie library's VideoDecoder::Flush recycles buffers until it finds one not reached, and with all of
   them reached it never returned: the movie never stopped, and the game sat on a black screen after its intro.
   The library also waits for the handle as a sync point event (VideoDecoderEventManager::SetFence), and the callback
   that event runs aborts unless TryWaitNativeSync says reached: an event for a handle not reached is signalled at the
   next submission, not when it is requested (hos_video_sync_defer, from nn_syncpt.c). */
#define SYNC_IDLE_TAG 0x5ec0000000000000ull
#define SYNC_IDLE_MASK 0x0000ffffffffffffull
int hos_video_sync_reached(uint64_t handle) {   /* (nn_gs.c: TryWaitNativeSync, TimedWaitNativeSync) */
    if ((handle & ~SYNC_IDLE_MASK) != SYNC_IDLE_TAG) return 1;
    return (handle & SYNC_IDLE_MASK) != ((uint64_t)InterlockedCompareExchange64(&submissions, 0, 0) & SYNC_IDLE_MASK);
}

static SRWLOCK waiter_lock = SRWLOCK_INIT;
static uint64_t waiters[32];   /* sync point events (their guest addresses) waiting for the next submission */
static int nwaiters;

/* RequestSyncPointEvent(event, handle): 1 when the event waits for the next submission, 0 when it is due now */
int hos_video_sync_defer(uint64_t event, uint64_t handle) {
    AcquireSRWLockExclusive(&waiter_lock);   /* (checked under the lock submitted() takes: no submission slips between) */
    int deferred = !hos_video_sync_reached(handle);
    if (deferred) {
        int i = 0;
        while (i < nwaiters && waiters[i] != event) i++;
        if (i == nwaiters && nwaiters < (int)(sizeof waiters / sizeof waiters[0])) waiters[nwaiters++] = event;
        else if (i == nwaiters) deferred = 0;   /* (full: signalled now, as before) */
    }
    ReleaseSRWLockExclusive(&waiter_lock);
    return deferred;
}

/* CancelSyncPointEvent(event) */
void hos_video_sync_cancel(uint64_t event) {
    AcquireSRWLockExclusive(&waiter_lock);
    for (int i = 0; i < nwaiters; i++)
        if (waiters[i] == event) { waiters[i] = waiters[--nwaiters]; break; }
    ReleaseSRWLockExclusive(&waiter_lock);
}

int hos_video_sync_waiting(uint64_t event) {   /* TryWaitSyncPointEvent(event): 1 while it waits for a submission */
    AcquireSRWLockExclusive(&waiter_lock);
    int i = 0;
    while (i < nwaiters && waiters[i] != event) i++;
    const int waiting = i < nwaiters;
    ReleaseSRWLockExclusive(&waiter_lock);
    return waiting;
}

void hos_system_event_signal(uint64_t key);
static uint64_t submitted(void) {   /* a submission: every handle given out before it is reached */
    uint64_t due[32];
    AcquireSRWLockExclusive(&waiter_lock);
    const uint64_t id = (uint64_t)InterlockedIncrement64(&submissions);
    const int n = nwaiters;
    memcpy(due, waiters, sizeof due);
    nwaiters = 0;
    ReleaseSRWLockExclusive(&waiter_lock);
    for (int i = 0; i < n; i++) hos_system_event_signal(due[i]);
    return id;
}

static void dec_submit(Ctx *c) {
    Dec *d = (Dec *)host_of(ARG(1), DEC_MAGIC);
    /* ((Triforce, 11-22, the performance audit's IO-34, after Source A's) Refused at once, with the console's result for
       it, while the limit's worth of submissions wait (video_input.h): the game submits it again later. Never the
       stream's last, and only by a decoder that decodes: one without would never make room. Before submitted(): a
       refusal is no submission, and must not move the count the idle buffers' sync handles are compared with. The
       event is cleared under the lock, with the flag input_room reads, so no room made on another thread is missed) */
    if (d && (d->ctx || d->mf) && input_limit()) {
        AcquireSRWLockExclusive(&d->lock);
        const int refuse = video_input_refuse(input_limit(), d->npending, d->qn, (int)(ARG(5) & 1));
        if (refuse) {
            if (!d->ready_clear) d->ready_clear = 1, hos_system_event_clear(d->ready);
            if (video_log() && d->movie.refused < 4)
                hos_log("video: a submission refused (pts %lld): %d wait to be decoded and %d to be taken", (long long)ARG(4),
                        d->npending, d->qn);
            d->movie.refused++;
        }
        ReleaseSRWLockExclusive(&d->lock);
        if (refuse) { RET(VIDEO_RESULT_INPUT_FULL); return; }
    }
    const uint64_t id = submitted();
    if (ARG(0)) G64(ARG(0)) = id;
    if (!d || (!d->ctx && !d->mf)) { RET(0); return; }
    AcquireSRWLockExclusive(&d->lock);
    /* (hookshot) the size is 64-bit: one past what an AVPacket holds was cut to a small packet and copied in whole; and
       the data must lie in guest memory */
    const void *data = ARG(2) && ARG(3) && ARG(3) <= INT_MAX - AV_INPUT_BUFFER_PADDING_SIZE ? hos_guest_range(ARG(2), ARG(3)) : NULL;
    if (ARG(2) && ARG(3) && !data) hos_log("video: submit of %#llx bytes at %#llx left out", (unsigned long long)ARG(3),
                                          (unsigned long long)ARG(2));
    if (data) {
        AVPacket *pkt = av_packet_alloc();
        if (pkt && av_new_packet(pkt, (int)ARG(3)) == 0) {
            memcpy(pkt->data, data, (size_t)ARG(3));
            pkt->pts = (int64_t)ARG(4);
            pending_push(d, pkt);
        } else {
            av_packet_free(&pkt);
        }
    }
    d->submits++;
    d->stopped = 0;
    if (ARG(5) & 1) pending_push(d, NULL);
    const int logged_one = d->log_submits > 0;
    if (logged_one) d->log_submits--;
    if (video_log() && (d->submits <= 8 || (ARG(5) & 1) || logged_one))
        hos_log("video: submit %lld (%llu bytes, pts %lld%s)", (long long)d->submits, (unsigned long long)ARG(3),
                (long long)ARG(4), (ARG(5) & 1) ? ", last" : "");
    if (d->worker) WakeAllConditionVariable(&d->work);   /* ((Triforce) decoded ahead, from now) */
    input_room(d);   /* ((Triforce, 11-22, IO-34) as at every unlock that ends a call: the event never stays clear with room) */
    ReleaseSRWLockExclusive(&d->lock);
    RET(0);
}
/* (d->lock held) the flush itself. With a worker the decoder is taken from it first (ahead_stop waits for the decode in
   flight, the lock let go meanwhile: a submission that comes in then is of the stream before, and goes with it); from
   there to ahead_go the lock is held, so the decoder, the lists and the queue are emptied as one step */
static void flush_locked(Dec *d) {
    ahead_stop(d);
    d->log_submits = 8;
    if (d->ctx) avcodec_flush_buffers(d->ctx);
    else mf_av1_flush(d->mf);
    pending_free(d);
    for (int i = 0; i < d->qn; i++) picture_free(&d->queue[(d->qhead + i) % MAX_QUEUE]);
    d->qhead = d->qn = 0;
    d->eos = 0;
    d->clock_set = 0;
    for (int i = 0; i < MAX_SLOTS; i++) d->slot_last[i] = 0;
    ahead_go(d);
}
static void dec_flush(Ctx *c, const char *what) {
    Dec *d = (Dec *)host_of(ARG(0), DEC_MAGIC);
    if (d && (d->ctx || d->mf)) {
        AcquireSRWLockExclusive(&d->lock);
        if (video_log())
            hos_log("video: %s after %lld submits and %lld acquires (%d queued, %s, lr %#llx)", what, (long long)d->submits,
                    (long long)d->acquires, d->qn, d->eos ? "at the end" : d->phead ? "submissions left" : "none left",
                    (unsigned long long)c->x[30]);
        movie_end(d);   /* ((Triforce, 11-22, IO-32) what the movie cost to decode, once; before the flush counts itself
                           (gen): what a decode still in flight gives is not counted into the next movie) */
        flush_locked(d);
        d->stopped = 1;
        input_room(d);   /* ((Triforce, 11-22, IO-34) nothing waits any more: ready for submissions) */
        ReleaseSRWLockExclusive(&d->lock);
    }
    RET(0);
}
/* RegisterXDecoderBuffer(decoder, u32 index, pool, u32 image) / UnregisterXDecoderBuffer(decoder, u32 index) */
static void dec_register(Ctx *c) {
    Dec *d = (Dec *)host_of(ARG(0), DEC_MAGIC);
    if (d && (uint32_t)ARG(1) < MAX_SLOTS) d->slots[(uint32_t)ARG(1)] = ARG(2), d->busy[(uint32_t)ARG(1)] = 0;
    RET(0);
}
static void dec_unregister(Ctx *c) {
    Dec *d = (Dec *)host_of(ARG(0), DEC_MAGIC);
    if (d && (uint32_t)ARG(1) < MAX_SLOTS) d->slots[(uint32_t)ARG(1)] = 0;
    RET(0);
}
/* AcquireXDecoderOutputBuffer(u32* index, NativeSyncHandle*, decoder): the oldest picture into a free buffer.
   ((Triforce, 11-22) The v0.6.0 branch gave the thread's virtual core up around this call (HOS_VIDEO_DECODE_AWAY); v0.7.0
   does so itself below (HOS_VIDEO_KEEP_CORE=1: kept), so that wrapper is gone. With the pictures decoded ahead
   ("decode ahead" above) the call decodes nothing and mostly waits for nothing; where it does wait for the worker,
   hos_cv_sleep gives the core up, with or without the switch) */
static void dec_acquire(Ctx *c) {
    Dec *d = (Dec *)host_of(ARG(2), DEC_MAGIC);
    if (ARG(1)) G64(ARG(1)) = 0;
    if (!d) { RET(RESULT_NO_OUTPUT); return; }
    /* (the library aborts on any failure here: the hardware call waits for a picture. Up to 100 ms by the clock for one
       decoded by another thread's submission, none after a Stop or Flush with nothing submitted since; then a free
       buffer as it was, so the caller is never refused. The wait was 50 sleeps of 2 ms, each 4-5 ms long on Windows:
       ~250 ms after a movie's Stop, while the game's main thread joined the movie thread, a frame that long at every
       load from the title. HOS_VIDEO_ACQUIRE_TRIES=1: the 50 sleeps as before.
       The decode runs without the thread's virtual core: other game threads run on it meanwhile. It is taken back only
       after the lock is let go, never under it (dec_submit holds a core while it waits for the lock).
       HOS_VIDEO_KEEP_CORE=1: the core held throughout, as before) */
    static int by_tries = -1, keep_core = -1;
    if (by_tries < 0) by_tries = getenv("HOS_VIDEO_ACQUIRE_TRIES") && atoi(getenv("HOS_VIDEO_ACQUIRE_TRIES")) == 1;
    if (keep_core < 0) keep_core = getenv("HOS_VIDEO_KEEP_CORE") && atoi(getenv("HOS_VIDEO_KEEP_CORE")) == 1;
    const int away = keep_core ? 0 : hos_vcore_away();
    AcquireSRWLockExclusive(&d->lock);
    const int64_t call_ns0 = d->st_ns;
    int64_t waited_ns = 0;
    if (!d->st_since) d->st_since = hos_now_ns();
    if (d->worker) {   /* ((Triforce) decoded ahead: the worker's picture, waited for only when none is there) */
        waited_ns = ahead_wait(d);
    } else {
        decode_pending(d);
        const int64_t wait_until = hos_now_ns() + 100000000;
        for (int tries = 0; !d->qn && !d->eos && (by_tries ? tries < 50 : !d->stopped && hos_now_ns() < wait_until); tries++) {
            ReleaseSRWLockExclusive(&d->lock);
            hos_sleep_ns(2000000);
            AcquireSRWLockExclusive(&d->lock);
            decode_pending(d);
        }
    }
    int slot = -1;
    for (int i = 0; i < MAX_SLOTS && slot < 0; i++)
        if (d->slots[i] && !d->busy[i] && host_of(d->slots[i], POOL_MAGIC)) slot = i;
    if (slot < 0) {
        input_room(d);   /* ((Triforce, 11-22, IO-34) here and at the two exits below: what was decoded or taken made room) */
        ReleaseSRWLockExclusive(&d->lock);
        if (away) hos_vcore_back();
        RET(RESULT_NO_OUTPUT);
        return;
    }
    d->acquires++;
    if (!d->qn) {   /* (nothing decoded: the buffer's last picture again; after the last submission, as the last) */
        d->busy[slot] = 1;
        if (d->eos) d->slot_last[slot] = 1, d->slot_pts[slot] = d->last_pts;   /* (the end at the last picture's time) */
        /* (nothing will come into this buffer: its sync is not reached. Nothing submitted, and with a worker nothing in
           the decoder or on its way to the queue either, which ahead_wait has waited out) */
        const int idle = !d->eos && !d->phead && !d->decoding && !d->uncommitted;
        if (idle && ARG(1))
            G64(ARG(1)) = SYNC_IDLE_TAG | ((uint64_t)InterlockedCompareExchange64(&submissions, 0, 0) & SYNC_IDLE_MASK);
        if (video_log()) hos_log("video: acquire %lld: nothing decoded%s, buffer %d again", (long long)d->acquires,
                                 d->eos ? " (the end)" : idle ? " (idle: its sync not reached)" : "", slot);
        else if (d->acquires == 1 && !d->eos)   /* (the start: the frame shows the buffer as it was, black since the pool's fill) */
            hos_log("video: the first buffer went out before the first picture was decoded (shown black)");
        input_room(d);
        ReleaseSRWLockExclusive(&d->lock);
        if (away) hos_vcore_back();
        if (ARG(0)) G32(ARG(0)) = (uint32_t)slot;
        RET(0);
        return;
    }
    {   /* (hookshot) The game takes one picture a frame, and the sound plays on: under 60 fps the movie fell behind its
           sound (the intro "slow motion, audio ahead", issues 146 and 179). Pictures behind the movie's clock are skipped:
           the next ones decoded, as the whole movie is submitted at once. HOS_VIDEO_NO_CATCHUP=1: as before.
           (Triforce) With the pictures decoded ahead only queued ones are skipped, down to the newest: nothing is decoded
           in the call, the worker decodes on into the room this makes and the next acquires skip what is still behind.
           The picture before the last queued one stays while that one's last flag is not settled (tail_unsettled): the
           one that goes out is never one the worker has yet to mark */
        /* ((Triforce, 11-22, the performance audit's THREAD-82, after Source A's) Decoding ahead to skip had no bound but
           the guard below. With a decoder slower than the movie every picture decoded to catch up puts the clock
           further ahead, so an acquire decoded hundreds of pictures with the lock held, threw them away, and the next
           one started further behind. It now stops when a decode takes longer than the gap between two pictures, or
           once this acquire has decoded for one gap, and shows the late picture it has (video_catchup.h): such a movie
           falls behind its sound instead, and its line says so. HOS_VIDEO_UNBOUNDED_CATCHUP=1: no bound, as before) */
        static int off = -1, unbounded = -1;
        if (off < 0) off = getenv("HOS_VIDEO_NO_CATCHUP") != NULL;
        if (unbounded < 0)
            unbounded = getenv("HOS_VIDEO_UNBOUNDED_CATCHUP") != NULL && atoi(getenv("HOS_VIDEO_UNBOUNDED_CATCHUP")) != 0;
        const int64_t now = hos_now_ns(), late = VIDEO_LATE_NS;   /* (a frame and a half at 60 fps) */
        Picture *h = &d->queue[d->qhead];
        if (!d->clock_set || h->pts < d->clock_pts) d->clock_set = 1, d->clock_ns = now, d->clock_pts = h->pts;   /* (a start, a loop) */
        int skipped = 0;
        for (int guard = 0; !off && guard < 600 && !d->queue[d->qhead].last; guard++) {
            if (!video_picture_late(d->queue[d->qhead].pts, d->clock_pts, d->clock_ns, now, late)) break;
            if (d->qn < 2) {
                if (d->worker || !d->phead) break;
                if (video_catchup_stop(unbounded, video_pace_spacing(&d->pace), d->pace.recent_ns, hos_now_ns() - now)) {
                    const int64_t due = d->clock_pts + (now - d->clock_ns);
                    if (video_log())
                        hos_log("video: the catch-up stops %.2f s behind: a decode takes %.1f ms lately, a picture is due "
                                "every %.1f ms, and this acquire has decoded for %.1f ms", (double)(due - d->queue[d->qhead].pts) / 1e9,
                                (double)d->pace.recent_ns / 1e6, (double)video_pace_spacing(&d->pace) / 1e6,
                                (double)(hos_now_ns() - now) / 1e6);
                    break;
                }
                decode_next(d);
                continue;
            }
            if (d->worker && d->qn == 2 && tail_unsettled(d)) break;
            picture_free(&d->queue[d->qhead]);
            d->qhead = (d->qhead + 1) % MAX_QUEUE, d->qn--;
            skipped++;
        }
        if (skipped && video_log()) hos_log("video: %d pictures skipped to catch up with the movie's clock", skipped);
        d->movie.skipped += skipped;   /* ((Triforce, 11-22, IO-32) and in the movie's line) */
        d->st_skipped += skipped;
    }
    {   /* ((Triforce) what this acquire waited for its picture: for the worker, or without one its own decoding) */
        const int64_t call_ns = d->worker ? waited_ns : d->st_ns - call_ns0;
        if (call_ns > d->st_call_max_ns) d->st_call_max_ns = call_ns;
        if (call_ns > 0) d->st_waited++;
        else d->st_ready++;
    }
    d->st_taken++;
    {   /* (Triforce) and none ahead of it. The game takes the next picture when its count of the movie's 60ths says so
           (hos_movie_frames, host/nn_vi.c), and while a movie plays at the 60 cap the frames are paced at 240
           (movie_pace.h) and the count follows their time, not the clock: at ~226 fps an opening's picture ran ahead,
           0.2 s after 6 s and 0.73 s at its end, while its sound kept the clock (heard as the sound coming late). A
           picture more than `early` ahead waits in the queue, and the buffer handed out shows the last picture again:
           copied into it from the buffer that has it, both read through ReadDecoderOutputImage* (OoT's). Not a movie's
           first picture, nor its last (the end is the game's to see). HOS_VIDEO_NO_HOLD=1: every picture handed out
           when asked, as before. tests/test_video_hold_early.py */
        static int no_hold = -1;
        if (no_hold < 0) no_hold = getenv("HOS_VIDEO_NO_HOLD") != NULL && atoi(getenv("HOS_VIDEO_NO_HOLD")) != 0;
        const int64_t early = 25000000;   /* (the late side's frame and a half) */
        const Picture *next = &d->queue[d->qhead];
        Pool *to = (Pool *)host_of(d->slots[slot], POOL_MAGIC);
        const int from_slot = d->shown_slot - 1;
        const Pool *from = from_slot >= 0 && from_slot < MAX_SLOTS && d->slot_pts[from_slot] == d->last_pts
                               ? (const Pool *)host_of(d->slots[from_slot], POOL_MAGIC) : NULL;
        if (!no_hold && d->clock_set && !next->last && next->pts - d->clock_pts > hos_now_ns() - d->clock_ns + early &&
            to && from && to->read_by_api && from->read_by_api && to->w == from->w && to->h == from->h && to->nv12 && from->nv12) {
            if (to != from) {
                memcpy(to->nv12, from->nv12, (size_t)to->w * to->h * 3 / 2);
                const int rgba = from->rgba && to->rgba && !from->rgba_stale;
                if (rgba) memcpy(to->rgba, from->rgba, (size_t)to->w * to->h * 4);
                to->rgba_stale = !rgba;
            }
            d->slot_pts[slot] = d->last_pts, d->slot_last[slot] = 0, d->busy[slot] = 1, d->shown_slot = slot + 1;
            d->held++;
            if (video_log())
                hos_log("video: acquire %lld: the next picture is %.0f ms ahead of the movie's clock: buffer %d shows the last again",
                        (long long)d->acquires, (double)(next->pts - d->clock_pts - (hos_now_ns() - d->clock_ns)) / 1e6, slot);
            input_room(d);
            ReleaseSRWLockExclusive(&d->lock);
            if (away) hos_vcore_back();
            if (ARG(0)) G32(ARG(0)) = (uint32_t)slot;
            RET(0);
            return;
        }
    }
    Picture *p = &d->queue[d->qhead];
    Pool *o = (Pool *)host_of(d->slots[slot], POOL_MAGIC);
    /* (the picture at the pool's size: rows and columns past either are left out) */
    const int ok = o->nv12 != NULL && p->nv12 != NULL;   /* (an allocation that failed: nothing copied; issue 342) */
    const int w = !ok ? 0 : p->w < o->w ? p->w : o->w, h = !ok ? 0 : p->h < o->h ? p->h : o->h;
    for (int y = 0; y < h; y++) {
        if (p->rgba && o->rgba) memcpy(o->rgba + (size_t)y * o->w * 4, p->rgba + (size_t)y * p->w * 4, (size_t)w * 4);
        memcpy(o->nv12 + (size_t)y * o->w, p->nv12 + (size_t)y * p->w, (size_t)w);
    }
    for (int y = 0; y < h / 2; y++)
        memcpy(o->nv12 + (size_t)o->w * o->h + (size_t)y * o->w, p->nv12 + (size_t)p->w * p->h + (size_t)y * p->w,
               (size_t)w);
    o->rgba_stale = !p->rgba;
    /* (hookshot) and into the pool's guest memory, as the hardware decoder leaves it (NV12, pitch = width, chroma right
       after the luma rows; RGBA when the memory has room for it and the pool's format is not NV12's). Not once the
       game reads the pool through ReadDecoderOutputImageNv12 / Rgba, as OoT's movie library does: its pools are
       format 3, so each 1080p picture was made RGBA and copied there for nothing (the movie is the same without it) */
    if (o->mem && o->mem_size && !o->read_by_api) {
        const size_t nv12_size = (size_t)o->w * o->h * 3 / 2, rgba_size = (size_t)o->w * o->h * 4;
        const int rgba = o->format != 0 && o->mem_size >= rgba_size;   /* (VideoDecoderOutputFormat 0: NV12) */
        const size_t need = rgba ? rgba_size : nv12_size;
        void *to = hos_guest_range(o->mem, need);   /* (hookshot: only into guest memory) */
        if (o->mem_size >= need && ok && to && (rgba ? o->rgba != NULL : 1)) {
            if (rgba && o->rgba_stale) pool_rgba(o);
            memcpy(to, rgba ? o->rgba : o->nv12, need);
            HOS_WRITTEN(to, need);
        }
    }
    d->slot_pts[slot] = d->last_pts = p->pts;
    d->slot_last[slot] = p->last;
    d->shown_slot = slot + 1;
    d->busy[slot] = 1;
    {   /* (hookshot) HOS_VIDEO_LOG: the picture's time against this decoder's movie clock, to see it fall behind the sound */
        if (video_log() && d->acquires % 60 == 0) {
            const int64_t now = hos_now_ns();
            hos_log("video: acquire %lld: picture at %.2f s, wall clock %.2f s (behind by %.2f s), %d decoded ahead", (long long)d->acquires,
                    (double)(p->pts - d->clock_pts) / 1e9, (double)(now - d->clock_ns) / 1e9,
                    (double)(now - d->clock_ns - (p->pts - d->clock_pts)) / 1e9, d->qn);
        }
    }
    if (video_log() && (d->acquires <= 8 || p->last || d->acquires % 300 == 0)) {
        uint64_t sum = 0, n = 0;   /* (the picture's mean luma and RGB, sampled: a black or garbage decode shows) */
        uint64_t rgb[3] = {0, 0, 0};
        for (int y = 0; y < p->h; y += 37)
            for (int x = 0; x < p->w; x += 41, n++) {
                sum += p->nv12[(size_t)y * p->w + x];
                for (int k = 0; k < 3 && p->rgba; k++) rgb[k] += p->rgba[((size_t)y * p->w + x) * 4 + k];
            }
        hos_log("video: acquire %lld: %dx%d pts %lld%s into buffer %d (mean Y %llu, RGB %llu %llu %llu)",
                (long long)d->acquires, p->w, p->h, (long long)p->pts, p->last ? " (last)" : "", slot,
                (unsigned long long)(n ? sum / n : 0), (unsigned long long)(n ? rgb[0] / n : 0),
                (unsigned long long)(n ? rgb[1] / n : 0), (unsigned long long)(n ? rgb[2] / n : 0));
    }
    if (d->st_taken >= 600 || (p->last && d->st_taken)) {   /* ((Triforce) what the decoding cost: one line per 600 pictures) */
        hos_log("video: %lld pictures taken in %.1f s: %lld decoded in %.1f ms each (the longest %.1f ms), %s; %lld acquires "
                "found their picture ready, %lld waited for it, %.1f ms at most in one acquire; %lld skipped to catch up with "
                "the movie's clock; the thread's virtual core %s for the call (HOS_VIDEO_KEEP_CORE)",
                (long long)d->st_taken, (double)(hos_now_ns() - d->st_since) / 1e9, (long long)d->st_decoded,
                d->st_decoded ? (double)d->st_ns / 1e6 / (double)d->st_decoded : 0.0, (double)d->st_max_ns / 1e6,
                d->worker ? "decoded ahead by a host thread (HOS_VIDEO_DECODE_AHEAD)" : "in the game's call",
                (long long)d->st_ready, (long long)d->st_waited, (double)d->st_call_max_ns / 1e6, (long long)d->st_skipped,
                keep_core ? "kept" : "given up");
        d->st_since = d->st_taken = d->st_decoded = d->st_ns = d->st_max_ns = d->st_call_max_ns = d->st_skipped = 0;
        d->st_ready = d->st_waited = 0;
    }
    picture_free(p);
    d->qhead = (d->qhead + 1) % MAX_QUEUE, d->qn--;
    if (d->worker) WakeAllConditionVariable(&d->work);   /* ((Triforce) room in the queue: the worker decodes on) */
    input_room(d);
    ReleaseSRWLockExclusive(&d->lock);
    if (away) hos_vcore_back();
    if (ARG(0)) G32(ARG(0)) = (uint32_t)slot;
    RET(0);
}
/* ReleaseXDecoderOutputBuffer(decoder, u32 index, NativeSyncHandle) */
static void dec_release(Ctx *c) {
    Dec *d = (Dec *)host_of(ARG(0), DEC_MAGIC);
    if (d && (uint32_t)ARG(1) < MAX_SLOTS) d->busy[(uint32_t)ARG(1)] = 0;
    RET(0);
}
/* GetXDecoderOutputBufferProperties(u16* w, u16* h, u16* display w, u16* display h, TimeSpan* pts, bool* last,
   decoder, u32 index) */
static void dec_properties(Ctx *c) {
    Dec *d = (Dec *)host_of(ARG(6), DEC_MAGIC);
    const uint32_t i = (uint32_t)ARG(7);
    const Pool *o = d && i < MAX_SLOTS ? (const Pool *)host_of(d->slots[i], POOL_MAGIC) : NULL;
    const uint16_t w = o ? (uint16_t)o->w : 0, h = o ? (uint16_t)o->h : 0;
    if (ARG(0)) *(uint16_t *)GP(ARG(0)) = w;
    if (ARG(1)) *(uint16_t *)GP(ARG(1)) = h;
    if (ARG(2)) *(uint16_t *)GP(ARG(2)) = w;
    if (ARG(3)) *(uint16_t *)GP(ARG(3)) = h;
    if (ARG(4)) G64(ARG(4)) = d && i < MAX_SLOTS ? (uint64_t)d->slot_pts[i] : 0;
    if (ARG(5)) *(uint8_t *)GP(ARG(5)) = d && i < MAX_SLOTS ? (uint8_t)d->slot_last[i] : 0;
    {   /* (HOS_VIDEO_LOG) the first times the game is told a picture is the last */
        static volatile LONG n;
        if (video_log() && d && i < MAX_SLOTS && d->slot_last[i] && InterlockedIncrement(&n) <= 8)
            hos_log("video: properties of buffer %u: the last picture, pts %lld (lr %#llx)", i, (long long)d->slot_pts[i],
                    (unsigned long long)c->x[30]);
    }
    RET(0);
}
/* GetXDecoderSubmissionReadyEvent(decoder). ((Triforce, 11-22, IO-34) The decoder's own event, clear while its input
   is full: it was one event for every decoder, always set. That one is still what an unknown decoder gets) */
static uint64_t ready_event(Ctx *c) {
    static uint64_t event;
    const Dec *d = (const Dec *)host_of(ARG(0), DEC_MAGIC);
    if (d && d->ready) return d->ready;
    if (!event) event = ready_new();
    return event;
}

/* VP9 */
HLE(_ZN2nn5codec36InitializeVp9DecoderByTransferMemoryEPNS0_14Vp9DecoderTypeEPvmmttjNS0_23VideoDecoderInputFormatENS0_24VideoDecoderOutputFormatENS0_22VideoDecoderOutputModeE) { dec_init(c, AV_CODEC_ID_VP9, "VP9"); }
HLE(_ZN2nn5codec34InitializeVp9DecoderByRemoteMemoryEPNS0_14Vp9DecoderTypeEmttjNS0_23VideoDecoderInputFormatENS0_24VideoDecoderOutputFormatENS0_22VideoDecoderOutputModeE) { dec_init(c, AV_CODEC_ID_VP9, "VP9"); }
HLE(_ZN2nn5codec18FinalizeVp9DecoderEPNS0_14Vp9DecoderTypeE) { dec_finalize(c); }
HLE(_ZN2nn5codec24RegisterVp9DecoderBufferEPNS0_14Vp9DecoderTypeEjPNS0_25VideoDecoderImagePoolTypeEj) { dec_register(c); }
HLE(_ZN2nn5codec26UnregisterVp9DecoderBufferEPNS0_14Vp9DecoderTypeEj) { dec_unregister(c); }
HLE(_ZN2nn5codec15StartVp9DecoderEPNS0_14Vp9DecoderTypeE) { RET(0); }
HLE(_ZN2nn5codec14StopVp9DecoderEPNS0_14Vp9DecoderTypeE) { dec_flush(c, "Stop"); }
HLE(_ZN2nn5codec15FlushVp9DecoderEPNS0_14Vp9DecoderTypeE) { dec_flush(c, "Flush"); }
HLE(_ZN2nn5codec33GetVp9DecoderSubmissionReadyEventEPNS0_14Vp9DecoderTypeE) { RET(ready_event(c)); }
HLE(_ZN2nn5codec27SubmitVp9DecoderInputBufferEPmPNS0_14Vp9DecoderTypeEPKvmNS_8TimeSpanEb) { dec_submit(c); }
HLE(_ZN2nn5codec36SubmitEncryptedVp9DecoderInputBufferEPmPNS0_14Vp9DecoderTypeEPKNS0_18EncryptionPropertyEPKvmNS_8TimeSpanEb) {
    const uint64_t id = submitted();
    if (ARG(0)) G64(ARG(0)) = id;
    RET(0);
}
HLE(_ZN2nn5codec29AcquireVp9DecoderOutputBufferEPjPNS_2gs16NativeSyncHandleEPNS0_14Vp9DecoderTypeE) { dec_acquire(c); }
HLE(_ZN2nn5codec29ReleaseVp9DecoderOutputBufferEPNS0_14Vp9DecoderTypeEjNS_2gs16NativeSyncHandleE) { dec_release(c); }
HLE(_ZN2nn5codec35GetVp9DecoderOutputBufferPropertiesEPtS1_S1_S1_PNS_8TimeSpanEPbPNS0_14Vp9DecoderTypeEj) { dec_properties(c); }

/* (hookshot) AV1: OoT's movies. FFmpeg's AV1 decoder if the build has one, else Media Foundation (host/mf_av1.c).
   Initialize...ByTransferMemory(decoder, memory, size, ?, u16 width, u16 height, ...), ...ByRemoteMemory(decoder,
   size, u16 width, u16 height, ...) */
HLE(_ZN2nn5codec36InitializeAv1DecoderByTransferMemoryEPNS0_14Av1DecoderTypeEPvmmttjNS0_23VideoDecoderInputFormatENS0_24VideoDecoderOutputFormatENS0_22VideoDecoderOutputModeE) {
    dec_init_sized(c, AV_CODEC_ID_AV1, "AV1", (int)(uint16_t)ARG(4), (int)(uint16_t)ARG(5));
}
HLE(_ZN2nn5codec34InitializeAv1DecoderByRemoteMemoryEPNS0_14Av1DecoderTypeEmttjNS0_23VideoDecoderInputFormatENS0_24VideoDecoderOutputFormatENS0_22VideoDecoderOutputModeE) {
    dec_init_sized(c, AV_CODEC_ID_AV1, "AV1", (int)(uint16_t)ARG(2), (int)(uint16_t)ARG(3));
}
HLE(_ZN2nn5codec18FinalizeAv1DecoderEPNS0_14Av1DecoderTypeE) { dec_finalize(c); }
HLE(_ZN2nn5codec24RegisterAv1DecoderBufferEPNS0_14Av1DecoderTypeEjPNS0_25VideoDecoderImagePoolTypeEj) { dec_register(c); }
HLE(_ZN2nn5codec15StartAv1DecoderEPNS0_14Av1DecoderTypeE) { RET(0); }
HLE(_ZN2nn5codec14StopAv1DecoderEPNS0_14Av1DecoderTypeE) { dec_flush(c, "Stop"); }
HLE(_ZN2nn5codec15FlushAv1DecoderEPNS0_14Av1DecoderTypeE) { dec_flush(c, "Flush"); }
HLE(_ZN2nn5codec33GetAv1DecoderSubmissionReadyEventEPNS0_14Av1DecoderTypeE) { RET(ready_event(c)); }
HLE(_ZN2nn5codec27SubmitAv1DecoderInputBufferEPmPNS0_14Av1DecoderTypeEPKvmNS_8TimeSpanEb) { dec_submit(c); }
HLE(_ZN2nn5codec29AcquireAv1DecoderOutputBufferEPjPNS_2gs16NativeSyncHandleEPNS0_14Av1DecoderTypeE) { dec_acquire(c); }
HLE(_ZN2nn5codec29ReleaseAv1DecoderOutputBufferEPNS0_14Av1DecoderTypeEjNS_2gs16NativeSyncHandleE) { dec_release(c); }
HLE(_ZN2nn5codec35GetAv1DecoderOutputBufferPropertiesEPtS1_S1_S1_PNS_8TimeSpanEPbPNS0_14Av1DecoderTypeEj) { dec_properties(c); }

/* VP8 */
HLE(_ZN2nn5codec36InitializeVp8DecoderByTransferMemoryEPNS0_14Vp8DecoderTypeEPvmmttjNS0_23VideoDecoderInputFormatENS0_24VideoDecoderOutputFormatENS0_22VideoDecoderOutputModeE) { dec_init(c, AV_CODEC_ID_VP8, "VP8"); }
HLE(_ZN2nn5codec34InitializeVp8DecoderByRemoteMemoryEPNS0_14Vp8DecoderTypeEmttjNS0_23VideoDecoderInputFormatENS0_24VideoDecoderOutputFormatENS0_22VideoDecoderOutputModeE) { dec_init(c, AV_CODEC_ID_VP8, "VP8"); }
HLE(_ZN2nn5codec18FinalizeVp8DecoderEPNS0_14Vp8DecoderTypeE) { dec_finalize(c); }
HLE(_ZN2nn5codec24RegisterVp8DecoderBufferEPNS0_14Vp8DecoderTypeEjPNS0_25VideoDecoderImagePoolTypeEj) { dec_register(c); }
HLE(_ZN2nn5codec26UnregisterVp8DecoderBufferEPNS0_14Vp8DecoderTypeEj) { dec_unregister(c); }
HLE(_ZN2nn5codec15StartVp8DecoderEPNS0_14Vp8DecoderTypeE) { RET(0); }
HLE(_ZN2nn5codec14StopVp8DecoderEPNS0_14Vp8DecoderTypeE) { dec_flush(c, "Stop"); }
HLE(_ZN2nn5codec15FlushVp8DecoderEPNS0_14Vp8DecoderTypeE) { dec_flush(c, "Flush"); }
HLE(_ZN2nn5codec33GetVp8DecoderSubmissionReadyEventEPNS0_14Vp8DecoderTypeE) { RET(ready_event(c)); }
HLE(_ZN2nn5codec27SubmitVp8DecoderInputBufferEPmPNS0_14Vp8DecoderTypeEPKvmNS_8TimeSpanEb) { dec_submit(c); }
HLE(_ZN2nn5codec29AcquireVp8DecoderOutputBufferEPjPNS_2gs16NativeSyncHandleEPNS0_14Vp8DecoderTypeE) { dec_acquire(c); }
HLE(_ZN2nn5codec29ReleaseVp8DecoderOutputBufferEPNS0_14Vp8DecoderTypeEjNS_2gs16NativeSyncHandleE) { dec_release(c); }
HLE(_ZN2nn5codec35GetVp8DecoderOutputBufferPropertiesEPtS1_S1_S1_PNS_8TimeSpanEPbPNS0_14Vp8DecoderTypeEj) { dec_properties(c); }
