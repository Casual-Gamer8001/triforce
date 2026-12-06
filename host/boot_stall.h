/* ((Triforce, 12-05) A start that never gets past its black screen: the watch's rule.

   Players' black screen at the start (v0.9.2, Windows, some starts and not others): the game presents at ~60 fps, one draw a
   frame, for good; its loading stops (the ParallelDecompThread's "zstd: 32 streams" line never comes), and the log names no
   wait. A good start draws two or more a frame within a few seconds (the startup logo). So at each of the game's presents
   (host/mkw_glue.c hos_boot_stall_presented) the renderer's counts are looked at once a second: a second of more than 1.5
   draws a frame ends the watch, and a limit (HOS_BOOT_STALL_S, 30 s) from the first present with no such second, and at
   least 10 seconds the renderer counted, says it is time to log every guest thread's state once (what each waits on). A
   renderer that does not count (WebGPU) makes no report.

   Plain C, no system calls: tests/test_boot_stall.py compiles it. */
#ifndef BOOT_STALL_H
#define BOOT_STALL_H
#include <stdint.h>

typedef struct {
    int64_t first_ns, sample_ns;    /* the first present; the last look */
    int64_t presents, draws;        /* the renderer's counts at the last look it answered */
    int have, counted, done;        /* (a look answered before; seconds counted at one draw a frame or less; the watch ended) */
} BootStall;

/* At a present: now (ns, never 0), whether the renderer answered (known) and its counts since the start (presents replayed,
   draws). 1 once, when it is time to log; 0 otherwise, and always after the watch ended */
static inline int boot_stall_present(BootStall *b, int64_t now, int known, int64_t presents, int64_t draws, int64_t limit_ns) {
    if (b->done || limit_ns <= 0) return 0;
    if (!b->first_ns) {
        b->first_ns = b->sample_ns = now;
        b->have = known, b->presents = presents, b->draws = draws;
        return 0;
    }
    if (now - b->sample_ns < 1000000000) return 0;
    b->sample_ns = now;
    if (known) {
        const int64_t frames = presents - b->presents, d = draws - b->draws;
        if (b->have && frames > 0) {
            if (2 * d > 3 * frames) {   /* (more than 1.5 draws a frame: the game shows its pictures) */
                b->done = 1;
                return 0;
            }
            b->counted++;
        }
        b->have = 1, b->presents = presents, b->draws = draws;
    }
    if (now - b->first_ns < limit_ns) return 0;
    b->done = 1;
    return b->counted >= 10;
}

#endif
