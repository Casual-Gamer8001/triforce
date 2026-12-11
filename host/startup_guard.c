/* ((Triforce, 12-08) The title's guard: a start that sits before the title with Threaded rendering on is started again with the
   replay thread off, and if it sits there again, with Threaded rendering off (gpu/vk/startup_guard.h has why and the rule).
   Windows: a thread from the start until the game's start-up logo is finished (nn_applet.c's FinishStartupLogo:
   hos_startup_logo_done) or the guard has acted. Elsewhere only the logo's flag.
   HOS_STARTUP_GUARD=0: no guard. HOS_STARTUP_GUARD_TEST=1 (lab): the logo taken as never finished and every second idle. */
#include "hos.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../gpu/vk/startup_guard.h"

static volatile int logo_done;

/* nn_applet.c: the game has finished its start-up logo (its own start is done) */
void hos_startup_logo_done(void) { __atomic_store_n(&logo_done, 1, __ATOMIC_RELEASE); }

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

int rx_option(int id, int otherwise);   /* host/rx_backend.c: the renderer's answers */
void hos_relaunch_ask(void);            /* host/hos_relaunch.c */
void hos_display_restart(void);         /* host/display.c: the window closed for a restart */

static char marker[MAX_PATH];

int rx_async_replay(void);   /* host/rx_backend.c: the replay thread runs (RX_VK_ASYNC, or Threaded rendering's answer) */
int rx_control_frame_info(int64_t *presents, int64_t *draws, int *width, int *height);   /* (rx_backend.c) */

static int guard_step_now(void) {   /* (the guard's restarts behind this run: TRIFORCE_STALL_RESTART) */
    const char *e = getenv("TRIFORCE_STALL_RESTART");
    return e ? atoi(e) : 0;
}

static DWORD WINAPI guard_main(void *arg) {
    (void)arg;
    const int step = guard_step_now();
    /* (lab: HOS_STARTUP_GUARD_TEST=1 takes the logo as never finished and every look as idle, to see the restarts) */
    const int test = getenv("HOS_STARTUP_GUARD_TEST") && atoi(getenv("HOS_STARTUP_GUARD_TEST")) == 1;
    StartupWatch w = {0};
    ULONGLONG last = 0;
    int told = 0;
    for (;;) {
        Sleep(500);
        if (!test && __atomic_load_n(&logo_done, __ATOMIC_ACQUIRE)) return 0;
        if (!rx_option(HOS_OPT_STARTUP_OVER, 0)) continue;
        const ULONGLONG now = GetTickCount64();
        if (last && now - last < 1000) continue;
        const double secs = last ? (double)(now - last) / 1000.0 : 0;
        last = now;
        int64_t presents = 0, draws = 0;
        int width = 0, height = 0;
        const int known = rx_control_frame_info(&presents, &draws, &width, &height);
        int stuck;
        if (test) w.idle++, stuck = w.idle >= STARTUP_GUARD_SECONDS;
        else stuck = startup_watch_look(&w, secs, known, (long long)presents, (long long)draws);
        const int async = rx_async_replay(), threaded = rx_option(HOS_OPT_THREADED_ANY, 0) > 0;
        const int act = startup_guard_step(stuck, 0, async, threaded, step);
        if (!stuck) continue;
        if (act == GUARD_WAIT) {
            if (!told) {
                told = 1;
                hos_log("startup guard: the game has sat before its title for %d seconds at one draw a frame; the replay thread and "
                        "Threaded rendering are off already: nothing left for the guard to turn off", w.idle);
            }
            continue;
        }
        const char *sw = act == GUARD_ASYNC_OFF ? "RX_VK_ASYNC=0" : "RX_VK_THREADED=0";
        if (marker[0]) {
            FILE *f = fopen(marker, "w");
            if (f) {
                fprintf(f, "%s\n%s\nDelete this file to try it again.\n", sw,
                        act == GUARD_ASYNC_OFF
                            ? "Threaded rendering's replay thread is kept off on this PC: a start sat before the title with it on "
                              "(Triforce's title guard)."
                            : "Threaded rendering is kept off on this PC: a start sat before the title with it on, and again with "
                              "its replay thread off (Triforce's title guard).");
                fclose(f);
            }
        }
        hos_log("startup guard: the game has sat before its title for %d seconds at one draw a frame with %s on: starting again with "
                "it off (%s; %s keeps it so on this PC; HOS_STARTUP_GUARD=0: no guard)", w.idle,
                act == GUARD_ASYNC_OFF ? "the replay thread" : "Threaded rendering", sw, STARTUP_GUARD_FILE);
        hos_log_flush();
        if (act == GUARD_ASYNC_OFF) {
            _putenv_s("RX_VK_ASYNC", "0");
            _putenv_s("TRIFORCE_STALL_RESTART", "1");
        } else {
            _putenv_s("RX_VK_ASYNC", "0");
            _putenv_s("RX_VK_THREADED", "0");
            _putenv_s("TRIFORCE_STALL_RESTART", "2");
        }
        hos_relaunch_ask();
        hos_display_restart();
        return 0;
    }
}
#endif

/* host/hos_main.c, before the window and the renderer start: the file of an earlier stuck start turns the switch it names off
   for this run (the replay thread, RX_VK_ASYNC=0, or Threaded rendering, RX_VK_THREADED=0; not where the player set that
   switch), and the guard starts */
void hos_startup_guard_start(void) {
    const char *g = getenv("HOS_STARTUP_GUARD");
    if (g && atoi(g) == 0) return;
#ifdef _WIN32
    /* (a run the guard started again writes over the stuck run's log: said here, first) */
    if (getenv("TRIFORCE_STALL_RESTART"))
        hos_log("startup guard: this run was started again by the title's guard: the run before sat before the title at one draw "
                "a frame; this one has %s off", guard_step_now() >= 2 ? "Threaded rendering" : "Threaded rendering's replay thread");
    char exe[MAX_PATH];
    const DWORD n = GetModuleFileNameA(NULL, exe, MAX_PATH);
    if (n && n < MAX_PATH) {
        char *slash = strrchr(exe, '\\');
        if (slash) {
            slash[1] = 0;
            snprintf(marker, sizeof marker, "%s%s", exe, STARTUP_GUARD_FILE);
        }
    }
    if (marker[0] && GetFileAttributesA(marker) != INVALID_FILE_ATTRIBUTES) {
        char text[512] = "";
        FILE *f = fopen(marker, "r");
        if (f) {
            const size_t got = fread(text, 1, sizeof text - 1, f);
            text[got] = 0;
            fclose(f);
        }
        if (startup_guard_file_step(text) == GUARD_THREADED_OFF) {
            if (!getenv("RX_VK_THREADED")) {
                _putenv_s("RX_VK_THREADED", "0");
                _putenv_s("TRIFORCE_STALL_RESTART", "2");   /* (no guard's restart this run: it is off already) */
                hos_log("startup guard: Threaded rendering off this run: earlier starts sat before the title with it on (%s; "
                        "delete it to try again)", STARTUP_GUARD_FILE);
            }
        } else if (!getenv("RX_VK_ASYNC")) {
            _putenv_s("RX_VK_ASYNC", "0");
            _putenv_s("TRIFORCE_STALL_RESTART", "1");   /* (its next step, Threaded rendering off, still open this run) */
            hos_log("startup guard: Threaded rendering's replay thread off this run: an earlier start sat before the title with it "
                    "on (%s; delete it to try again)", STARTUP_GUARD_FILE);
        }
    }
    HANDLE t = CreateThread(NULL, 0, guard_main, NULL, 0, NULL);
    if (t) CloseHandle(t);
#endif
}
