/* ((Triforce, 12-08) The title's guard (host/startup_guard.c), the renderer's part and the rule, apart so that
   tests/test_startup_guard.py runs it. Not in vk_api.h: that file is in the shaders' stamp, and a new option there would make
   every player prepare the shaders again.

   Why. Some PCs sat on a black screen before the title with Threaded rendering on (Auto or On), for good or until the window
   lost and got back focus (#bug-tracker "Black screen at start", RTX 5070 Ti, 8 cores, Auto: "changed [threaded_rendering] to
   0 and it worked"; "Game stalls on initial loads until alt+tab", RTX 3080, On; v0.9.2's black-screen-at-boot reports, the
   12-04 pass): the renderer's start-up was over in seconds, the game never called nn::oe::FinishStartupLogo (the end of its
   own start, a second or two later on every other PC). Of Threaded rendering's threads it is the replay thread's: a player
   whose starts sat there two times in five (RTX 5060 Ti) turned that thread alone off (RX_VK_ASYNC=0 in triforce_env.txt) and
   started the game over 20 times, each to the title (#bug-tracker "Black Screen at start", 12-07). On those starts the game's
   title data (32 compressed streams, 213.7 MB) is never asked for; two of its loading threads are each time inside the same
   command-buffer call of its texture uploads (f_809e9d60, lr 0x809e9e58), every other thread asleep. The cause inside the
   replay thread is not found yet, and the lab's starts (the window never in front) do not show it.

   What. Once the renderer's start-up is over (HOS_OPT_STARTUP_OVER), the host looks at the renderer's counts once a second
   until the game finishes its start-up logo. A second counts as idle when the game presented at STARTUP_GUARD_MIN_FPS or more
   with at most 1.5 draws a frame: the stuck starts present one draw a frame at 60 to 160 fps (the screen's rate or the cap),
   while a slow PC still at work on its start presents a few frames a second (a 6-core PC with an RTX 4060 Ti took two minutes
   from its start-up to the logo's end at 2 to 15 fps, #bug-tracker 12-07: a guard by the clock alone would have started it
   again for nothing). After STARTUP_GUARD_SECONDS idle seconds the start is started again, once a step: first with the replay
   thread off (RX_VK_ASYNC=0: the recorder and present threads stay), then, if that start sits there too, with Threaded
   rendering off (RX_VK_THREADED=0). The game folder keeps triforce_threaded_stall.txt naming the switch, so the next starts on
   this PC begin with it (said in the log; delete the file to try again; the switch set by the player goes over the file).
   HOS_STARTUP_GUARD=0: no guard. */
#pragma once

enum { HOS_OPT_STARTUP_OVER = 381 };   /* (option: 1 once the renderer's start-up work is over, 0 before) */
enum { HOS_OPT_THREADED_ANY = 382 };
enum { HOS_OPT_REPLAY_LOG = 383 };     /* (option: asked once by a stuck start's look (host/mkw_glue.c): the renderer logs its replay's
                                          state, the stopped queues and the events they wait for; answers 1) */   /* (option: 1 while any of Threaded rendering's threads runs; HOS_OPT_RENDER_THREAD, 380,
                                          answers for its replay thread alone, and is 0 with RX_VK_ASYNC=0) */

#define STARTUP_GUARD_SECONDS 30   /* (idle seconds: the boot stall's own line, HOS_BOOT_STALL_S, is at 30 s too) */
#define STARTUP_GUARD_MIN_FPS 24
#define STARTUP_GUARD_FILE "triforce_threaded_stall.txt"

/* What the guard does for a start: nothing, a start again with the replay thread off, or with Threaded rendering off */
enum { GUARD_WAIT = 0, GUARD_ASYNC_OFF = 1, GUARD_THREADED_OFF = 2 };

typedef struct {
    int have, idle;              /* (a look answered before; idle seconds so far) */
    long long presents, draws;   /* (the renderer's counts at the last look it answered) */
} StartupWatch;

/* A look, about once a second, after the renderer's start-up is over: secs since the last look, whether the renderer answered
   (known) and its counts since the start. 1 when the start counts as stuck (STARTUP_GUARD_SECONDS idle seconds) */
static inline int startup_watch_look(StartupWatch *w, double secs, int known, long long presents, long long draws) {
    if (!known) return 0;
    if (w->have && secs > 0) {
        const long long frames = presents - w->presents, d = draws - w->draws;
        if (frames > 0 && (double)frames >= STARTUP_GUARD_MIN_FPS * secs && 2 * d <= 3 * frames) w->idle++;
    }
    w->have = 1, w->presents = presents, w->draws = draws;
    return w->idle >= STARTUP_GUARD_SECONDS;
}

/* stuck: startup_watch_look's answer; logo_done: the game has finished its start-up logo; async_on: the replay thread runs;
   threaded_on: Threaded rendering is on (any of its threads); step: the guard's restarts behind this run (0: none, 1: the
   replay thread's, 2: Threaded rendering's) */
static inline int startup_guard_step(int stuck, int logo_done, int async_on, int threaded_on, int step) {
    if (!stuck || logo_done) return GUARD_WAIT;
    if (async_on && step < 1) return GUARD_ASYNC_OFF;
    if (threaded_on && step < 2) return GUARD_THREADED_OFF;
    return GUARD_WAIT;
}

/* The file's word for the next starts: GUARD_THREADED_OFF where it names RX_VK_THREADED=0, else GUARD_ASYNC_OFF (the replay
   thread off, also for a file of the guard's first build, which named no switch) */
static inline int startup_guard_file_step(const char *text) {
    for (const char *p = text; p && *p; p++) {
        const char *k = "RX_VK_THREADED=0";
        int i = 0;
        while (k[i] && p[i] == k[i]) i++;
        if (!k[i]) return GUARD_THREADED_OFF;
    }
    return GUARD_ASYNC_OFF;
}
