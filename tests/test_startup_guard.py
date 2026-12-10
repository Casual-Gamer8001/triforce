"""The title's guard (gpu/vk/startup_guard.h, host/startup_guard.c; 12-08): a start that sits before the title with Threaded
rendering on is started again with its replay thread off (RX_VK_ASYNC=0, a player's fix), then if it sits there again with
Threaded rendering off, and the game folder's triforce_threaded_stall.txt names the switch for the next starts.

- the rule, compiled and run: a second is idle at 24 fps or more and 1.5 draws a frame or less; 30 idle seconds are stuck; a
  slow start (2 to 15 fps, a real one of two minutes) and a start that draws its logo never are; the steps (the replay
  thread, then Threaded rendering, then nothing) and the file's word;
- the source (read): the renderer answers HOS_OPT_STARTUP_OVER from startup_work_over, set when its start-up work ends; the
  option id is not in vk_api.h (the shaders' stamp); FinishStartupLogo tells the guard; hos_main starts it before the window;
  the guard's restarts set RX_VK_ASYNC=0 (then RX_VK_THREADED=0) and TRIFORCE_STALL_RESTART and close the window for a restart;
  the file turns the switch it names off at the next start unless the player set it; HOS_STARTUP_GUARD is documented.

    python -I -B tests/test_startup_guard.py [--cc gcc]
"""
import argparse
import shutil
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "gcc"]
ROOT = Path(__file__).resolve().parents[1]

RULE = r"""
#include "startup_guard.h"
#include <stdio.h>
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)
/* seconds of the renderer's counts at a frame rate and draws a frame (its totals go on from the watch's last) */
static int feed(StartupWatch *w, int seconds, double fps, double draws_a_frame) {
    int stuck = 0;
    for (int i = 0; i < seconds; i++) {
        const long long p = w->presents + (long long)fps, d = w->draws + (long long)(fps * draws_a_frame);
        stuck = startup_watch_look(w, 1.0, 1, p, d);
    }
    return stuck;
}
int main(void) {
    {   /* the stuck starts: one draw a frame at 72 to 160 fps: stuck at 30 idle seconds, not before */
        StartupWatch w = {0};
        CHECK(!feed(&w, 30, 142, 1.0));      /* (the first look only takes the counts: 29 idle seconds) */
        CHECK(feed(&w, 1, 142, 1.0));
        StartupWatch v = {0};
        CHECK(!feed(&v, 30, 72, 1.0));
        CHECK(feed(&v, 1, 72, 1.0));
    }
    {   /* a slow start at work: 2 to 15 fps for two minutes (RTX 4060 Ti, 6 cores): never stuck */
        StartupWatch w = {0};
        CHECK(!feed(&w, 120, 15, 1.0));
        CHECK(!feed(&w, 60, 2, 1.0));
        CHECK(w.idle == 0);
    }
    {   /* the logo drawn (two draws a frame): those seconds are not idle */
        StartupWatch w = {0};
        CHECK(!feed(&w, 200, 500, 2.0));
        CHECK(w.idle == 0);
    }
    {   /* the renderer not answering: nothing counted */
        StartupWatch w = {0};
        for (int i = 0; i < 100; i++) CHECK(!startup_watch_look(&w, 1.0, 0, i * 100, i * 100));
        CHECK(w.idle == 0);
    }
    /* the steps */
    CHECK(startup_guard_step(1, 0, 1, 1, 0) == GUARD_ASYNC_OFF);       /* (first the replay thread, the players' fix) */
    CHECK(startup_guard_step(1, 0, 0, 1, 1) == GUARD_THREADED_OFF);    /* (stuck again with it off: Threaded rendering) */
    CHECK(startup_guard_step(1, 0, 0, 1, 0) == GUARD_THREADED_OFF);    /* (the player had the replay thread off already) */
    CHECK(startup_guard_step(1, 0, 0, 0, 2) == GUARD_WAIT);            /* (nothing left) */
    CHECK(startup_guard_step(1, 0, 0, 0, 0) == GUARD_WAIT);            /* (Threaded rendering off: nothing to turn off) */
    CHECK(startup_guard_step(0, 0, 1, 1, 0) == GUARD_WAIT);            /* (not stuck) */
    CHECK(startup_guard_step(1, 1, 1, 1, 0) == GUARD_WAIT);            /* (the title reached) */
    /* the file's word */
    CHECK(startup_guard_file_step("RX_VK_THREADED=0\nThreaded rendering is kept off") == GUARD_THREADED_OFF);
    CHECK(startup_guard_file_step("RX_VK_ASYNC=0\nThreaded rendering's replay thread is kept off") == GUARD_ASYNC_OFF);
    CHECK(startup_guard_file_step("Threaded rendering is kept off on this PC") == GUARD_ASYNC_OFF);   /* (the first build's) */
    CHECK(startup_guard_file_step("") == GUARD_ASYNC_OFF);
    printf("PASS rule\n");
    return 0;
}
"""


def need(where, text, needles):
    for n in needles:
        if n not in text:
            raise SystemExit(f"{where} no longer has: {n}")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--cc", default=shutil.which("gcc") or shutil.which("clang") or "gcc")
    args = ap.parse_args()
    read = lambda p: (ROOT / p).read_text(encoding="utf-8")
    need("gpu/vk/vk_replay.cpp", read("gpu/vk/vk_replay.cpp"),
         ['#include "startup_guard.h"', "if (id == HOS_OPT_STARTUP_OVER) return startup_work_over.load() ? 1 : 0;",
          "if (id == HOS_OPT_THREADED_ANY) return threaded_on() ? 1 : 0;"])
    need("gpu/vk/vk_main.cpp", read("gpu/vk/vk_main.cpp"), ["startup_work_on.store(false), startup_work_over.store(true)"])
    need("gpu/vk/vk_memory.cpp", read("gpu/vk/vk_memory.cpp"), ["std::atomic<bool> startup_work_over{false};"])
    if "HOS_OPT_STARTUP_OVER" in read("gpu/vk/vk_api.h") or "HOS_OPT_THREADED_ANY" in read("gpu/vk/vk_api.h"):
        raise SystemExit("gpu/vk/vk_api.h has HOS_OPT_STARTUP_OVER: that file is in the shaders' stamp")
    need("host/nn_applet.c", read("host/nn_applet.c"), ["hos_startup_logo_done();"])
    main_c = read("host/hos_main.c")
    if main_c.index("hos_startup_guard_start();") > main_c.index("    hos_display_start();  /* the game's window"):
        raise SystemExit("host/hos_main.c starts the guard after the window (the renderer reads RX_VK_THREADED there)")
    guard = read("host/startup_guard.c")
    need("host/startup_guard.c", guard,
         ["rx_option(HOS_OPT_STARTUP_OVER, 0)", "rx_option(HOS_OPT_THREADED_ANY, 0)", "startup_watch_look(&w, secs, known,",
          "startup_guard_step(stuck, 0, async, threaded, step)", "rx_async_replay()", "rx_control_frame_info(",
          '_putenv_s("RX_VK_ASYNC", "0");', '_putenv_s("RX_VK_THREADED", "0");', '_putenv_s("TRIFORCE_STALL_RESTART", "1");',
          '_putenv_s("TRIFORCE_STALL_RESTART", "2");', "hos_relaunch_ask();", "hos_display_restart();",
          "startup_guard_file_step(text) == GUARD_THREADED_OFF", '!getenv("RX_VK_THREADED")', '!getenv("RX_VK_ASYNC")',
          'getenv("HOS_STARTUP_GUARD")', "this run was started again by the title's guard"])
    need("host/display.c", read("host/display.c"), ["void hos_display_restart(void) {", "PostMessageA(hwnd, WM_APP + 9, 0, 0);"])
    need("docs/development.md", read("docs/development.md"), ["`HOS_STARTUP_GUARD=0`", "triforce_threaded_stall.txt", "`RX_VK_ASYNC=0`"])
    with tempfile.TemporaryDirectory(prefix="startup-guard-") as tmp:
        src, exe = Path(tmp) / "rule.c", Path(tmp) / "rule.exe"
        src.write_text(RULE, encoding="utf-8")
        subprocess.run([args.cc, "-std=c11", "-O1", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "gpu/vk"), str(src), "-o", str(exe)],
                       check=True)
        subprocess.run([str(exe)], check=True)
    print("PASS: the title's guard: idle seconds (a slow start is not stuck), the replay thread off first, then Threaded rendering, the file's word")


if __name__ == "__main__":
    main()
