"""A start stuck at its black screen logs every guest thread's state once (host/boot_stall.h, host/mkw_glue.c).

Players' black screen at the start (v0.9.2): the game presents ~60 fps of one draw a frame for good, its loading stopped, and
the log named no wait. A good start draws two or more a frame within seconds (the startup logo). The watch looks at the
renderer's counts once a second at the game's presents: a second of more than 1.5 draws a frame ends it; HOS_BOOT_STALL_S
(30 s) from the first present without one, with at least 10 seconds counted, says to log once (hos_thread_snapshot and the
kernel's waiters). A renderer that does not count makes no report.

host/boot_stall.h is compiled and run through: a stuck start (one draw a frame) reports once at 30 s and never again; a good
start (two draws a frame at 5 s) never reports; a start whose renderer never answers never reports; one that answers late
still reports when 10 seconds were counted; 0 turns it off. The source is read: nvn_native.c's present calls the watch,
whose glue reads HOS_BOOT_STALL_S, looks at most once a second, and logs the snapshot and the kernel's waiters.

    python -I -B tests/test_boot_stall.py [--cc clang]
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

RUN_ALL_ARGS = ["--cc", "clang"]

ROOT = Path(__file__).resolve().parents[1]


def fail(message):
    raise SystemExit("FAIL: " + message)


def block(source, marker):
    start = source.index(marker)
    end = source.index("{", start) + 1
    depth = 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


HARNESS = r"""
#include <stdio.h>
#include "boot_stall.h"
static int bad;
static void check(int ok, const char *what) { if (!ok) { printf("FAIL: %s\n", what); bad = 1; } }
#define S 1000000000LL
/* 60 presents a second for `secs` seconds from t0, draws_per_frame each (0: the renderer never answers before `answers_at`) */
static int run(BootStall *b, double secs, int draws_per_frame, double answers_at, int64_t limit, int *reported_at) {
    int reports = 0;
    int64_t presents = 0, draws = 0;
    for (int i = 0; i < (int)(secs * 60); i++) {
        const int64_t now = 5 * S + (int64_t)i * S / 60;
        presents++, draws += draws_per_frame;
        const int known = i >= (int)(answers_at * 60);
        if (boot_stall_present(b, now, known, presents, draws, limit)) {
            reports++;
            if (reported_at) *reported_at = i / 60;
        }
    }
    return reports;
}
int main(void) {
    BootStall b = {0};
    int at = -1;
    check(run(&b, 120, 1, 0, 30 * S, &at) == 1 && at >= 29 && at <= 31, "a start at one draw a frame reports once, at 30 s");
    BootStall g = {0};
    check(run(&g, 120, 2, 0, 30 * S, 0) == 0 && g.done, "a start at two draws a frame never reports, and the watch ends");
    BootStall late_good = {0};   /* (one draw a frame for 10 s, then the logo's two: the watch ends there) */
    int64_t p = 0, d = 0, reports = 0;
    for (int i = 0; i < 60 * 60; i++) {
        p++, d += i < 600 ? 1 : 2;
        reports += boot_stall_present(&late_good, 5 * S + (int64_t)i * S / 60, 1, p, d, 30 * S);
    }
    check(reports == 0 && late_good.done, "a start that draws its logo after 10 s never reports");
    BootStall none = {0};
    check(run(&none, 120, 1, 1e9, 30 * S, 0) == 0, "a renderer that never answers: no report");
    BootStall late = {0};
    check(run(&late, 120, 1, 15, 30 * S, 0) == 1, "a renderer that answers from 15 s: 15 seconds counted by 30 s, a report");
    BootStall later = {0};
    check(run(&later, 120, 1, 25, 30 * S, 0) == 0, "a renderer that answers from 25 s: under 10 seconds counted, no report");
    BootStall off = {0};
    check(run(&off, 120, 1, 0, 0, 0) == 0, "HOS_BOOT_STALL_S=0: off");
    puts(bad ? "FAILED" : "ok");
    return bad;
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="clang")
    args = parser.parse_args()
    host = ROOT / "host"
    nvn = (host / "nvn_native.c").read_text(encoding="utf-8")
    glue = (host / "mkw_glue.c").read_text(encoding="utf-8")
    try:
        present = block(nvn, "NV(nvnQueuePresentTexture) {")
        watch = block(glue, "void hos_boot_stall_presented(void) {")
    except ValueError as e:
        fail("a function this test reads is not there (%s)" % e)
    if "hos_boot_stall_presented();" not in present or \
            present.index("hos_boot_stall_presented();") < present.index("InterlockedIncrement64(&hos_present_count);"):
        fail("the game's present does not call the watch after it counts the present")
    for needle, what in (('getenv("HOS_BOOT_STALL_S")', "the switch"), (": 30;", "the 30 s default"),
                         ("now - watch.sample_ns < 1000000000) return;", "a look at most once a second"),
                         ("rx_control_frame_info(", "the renderer's counts"), ("boot_stall_present(", "the rule"),
                         ("hos_thread_snapshot(", "every thread's state"), ("hos_kernel_waiters_dump();", "the kernel's waiters")):
        if needle not in watch:
            fail("hos_boot_stall_presented: no %s (%r)" % (what, needle))
    compiler = shutil.which(args.cc)
    if not compiler:
        raise SystemExit("C compiler not found: " + args.cc)
    flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    with tempfile.TemporaryDirectory(prefix="boot-stall-") as temporary:
        folder = Path(temporary)
        (folder / "fixture.c").write_text(HARNESS, encoding="utf-8")
        exe = folder / ("fixture.exe" if os.name == "nt" else "fixture")
        built = subprocess.run([compiler, "-std=gnu17", "-O1", "-w", "-I", str(host), str(folder / "fixture.c"), "-o", str(exe)],
                               capture_output=True, text=True, timeout=180)
        if built.returncode:
            print(built.stdout + built.stderr)
            fail("the fixture did not build")
        result = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60, creationflags=flags)
        print(result.stdout.strip())
        if result.returncode:
            fail("the rule")
    print("PASS: a start at one draw a frame reports once at HOS_BOOT_STALL_S (30 s); a start that draws its logo, a renderer "
          "that does not count, under 10 counted seconds, and 0 never do; the present calls the watch, which logs the threads")


if __name__ == "__main__":
    main()
