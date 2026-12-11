"""(Triforce, 11-26) The benchmark's camera turn as a measurement switch (host/hos_bench.c HOS_BENCH_PAN). No game, no GPU:
the source is read, and bench_pan is cut out of it and compiled with a C compiler.

- HOS_BENCH_PAN=<percent> is read once at the benchmark's start into B.pan. bench_pan, compiled, gives PAN (the right stick
  at 35%) unset or empty, and for a value that is not a number (nan too) or outside 0-100, which it marks rejected; the
  leading number counts (35% is 35), rounded up as PAN is, so 35 gives PAN;
- exactly two places push the stick, one in the settling and one in the measuring, and both push B.pan; the boot and the
  travel push none;
- when the variable is set, the push in force is logged once (a rejected value too) and the results have "pan";
- docs/development.md has the row, under "Time and profiles", with HOS_BENCH_SCENES' form and the default scenes, which
  are the source's.
- ((Triforce, 12-07) results version 2 and the live trials, HOS_BENCH_TRIALS: parse_trials, trial_at and a window's
  figures (total_change, per_frame_ms, parts_of) cut out and compiled: the entries kept and those left out, the order
  reversed in every other scene measured, a running total that wrapped between a window's two reads. Then (Windows) the
  whole of host/hos_bench.c compiled with a stand-in game and renderer, and a run of two scenes driven through it, once
  with trials and the helper-thread test and once with neither and no GPU time: the v1 fields in their order and form and
  the v2 ones after them; the still view and each trial with the renderer's figures, in the order asked; the settings sent
  and put back in turned order, the helper test's hold let go first; the camera still through them; each trial measured
  only once the renderer said its settings were in; the panel's words. docs/development.md has their row.

    python -I -B tests/test_bench_pan.py [--cc clang]
"""
import argparse
import json
import os
import re
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "clang"]

ROOT = Path(__file__).resolve().parents[1]
PAN = 11469

# bench_pan cut from the source, given each value of stdin's lines (unset first): the push and whether it was rejected
HARNESS = r"""
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define PAN %(pan)d
%(bench_pan)s
int main(void) {
    char line[256];
    int rejected = -1, pan = bench_pan(NULL, &rejected);
    printf("%%d %%d\n", pan, rejected);
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\r\n")] = 0;
        rejected = -1, pan = bench_pan(line, &rejected);
        printf("%%d %%d\n", pan, rejected);
    }
    return 0;
}
"""

# (HOS_BENCH_PAN's value, the push, rejected)
CASES = [
    ("", PAN, 0),
    (" ", PAN, 1), ("x", PAN, 1), ("off", PAN, 1), ('"0"', PAN, 1),
    ("-1", PAN, 1), ("101", PAN, 1), ("100.5", PAN, 1), ("inf", PAN, 1), ("-inf", PAN, 1),
    ("nan", PAN, 1), ("-nan", PAN, 1), ("NAN", PAN, 1), ("nan(1)", PAN, 1),
    ("0", 0, 0), ("-0", 0, 0), ("100", 32767, 0), ("35", PAN, 0), ("35%", PAN, 0), (" 35", PAN, 0),
    ("50", 16384, 0), ("10", 3277, 0), ("0.5", 164, 0),
]


def check(ok, what):
    if not ok:
        raise SystemExit("FAIL: " + what)


def function(text, head):
    start = text.find(head)
    check(start >= 0, "%s is missing" % head.rstrip(" {("))
    return text[start:text.index("\n}\n", start) + 3]


def in_order(text, steps, what):
    at = 0
    for s in steps:
        i = text.find(s, at)
        check(i >= 0, "%s: %r is missing or out of order" % (what, s))
        at = i + len(s)


def compiled(cc, parse):
    """[(push, rejected)] for unset, then for each of CASES"""
    flags = subprocess.CREATE_NO_WINDOW | subprocess.BELOW_NORMAL_PRIORITY_CLASS if os.name == "nt" else 0
    with tempfile.TemporaryDirectory(prefix="bench-pan-") as tmp:
        src, exe = Path(tmp) / "bench_pan.c", Path(tmp) / "bench_pan.exe"
        src.write_text(HARNESS % {"pan": PAN, "bench_pan": parse}, encoding="utf-8")
        build = subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe), "-lm"],
                               creationflags=flags, capture_output=True, text=True, timeout=120)
        check(build.returncode == 0, "bench_pan does not compile:\n" + build.stdout + build.stderr)
        run = subprocess.run([str(exe)], input="".join(v + "\n" for v, _, _ in CASES), creationflags=flags,
                             capture_output=True, text=True, timeout=60)
        check(run.returncode == 0, "the bench_pan harness failed:\n" + run.stderr)
    return [tuple(int(x) for x in line.split()) for line in run.stdout.splitlines()]


# ---- ((Triforce, 12-07) results version 2 and the live trials ----

# parse_trials, trial_at and a window's figures cut from the source: "parse" reads stdin's lines (and NULL first), "order"
# prints each trial order, "parts" reads lines of ten totals (a window's start, then its end)
TRIALS_HARNESS = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
@DECLS@
@FUNCS@
int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "";
    if (!strcmp(mode, "parse")) {
        Trial t[MAX_TRIALS + 2];
        int dropped = -1, n = parse_trials(NULL, t, MAX_TRIALS, &dropped);
        printf("%d %d\n", n, dropped);
        char line[4096];
        while (fgets(line, sizeof line, stdin)) {
            line[strcspn(line, "\r\n")] = 0;
            dropped = -1, n = parse_trials(line, t, MAX_TRIALS, &dropped);
            printf("%d %d\n", n, dropped);
            for (int i = 0; i < n; i++) printf("%s\t%s\n", t[i].name, t[i].set);
        }
    } else if (!strcmp(mode, "order")) {
        for (int n = 1; n <= MAX_TRIALS; n++)
            for (int m = 0; m < 4; m++) {
                printf("%d %d", n, m);
                for (int k = 0; k < n; k++) printf(" %d", trial_at(k, n, m));
                printf("\n");
            }
    } else if (!strcmp(mode, "parts")) {
        unsigned long v[2 * TOT_N];
        while (1) {
            int got = 0;
            for (int i = 0; i < 2 * TOT_N; i++) got += scanf("%lu", &v[i]) == 1;
            if (got != 2 * TOT_N) break;
            uint32_t a[TOT_N], z[TOT_N];
            for (int i = 0; i < TOT_N; i++) a[i] = (uint32_t)v[i], z[i] = (uint32_t)v[TOT_N + i];
            const Parts p = parts_of(a, z);
            printf("%u %d %.6f %.6f %.6f %.6f\n", p.game_frames, p.gpu_moved, p.gpu_ms, p.prep_ms, p.pipe_ms, p.shader_ms);
        }
    }
    return 0;
}
"""

LONG_SETTINGS = ",".join("key%d=%d" % (i, i) for i in range(40))
# (HOS_BENCH_TRIALS, the trials kept as (name, settings), how many left out)
TRIAL_CASES = [
    ("", [], 0),
    ("DLSS Quality|dlss=1,resolution=3;AA off|aa=1;Grass nearer|grass_distance=1;Evil HD|evil_hd=1",
     [("DLSS Quality", "dlss=1,resolution=3"), ("AA off", "aa=1"), ("Grass nearer", "grass_distance=1"), ("Evil HD", "evil_hd=1")], 0),
    ("  Spaced name  |  dlss = 1 , resolution= -3 ;", [("Spaced name", "dlss=1,resolution=-3")], 0),
    ("Commas|,anti-aliasing=0,,shadow_resolution=+2,", [("Commas", "anti-aliasing=0,shadow_resolution=+2")], 0),
    ("NoBar dlss=1;|dlss=1;Empty|;Blank| , ;Bad|dlss;Bad2|dlss=x;Bad3|dl ss=1;Sign|aa=-;Ok|aa=+2",
     [("Ok", "aa=+2")], 8),
    (";;; ; ;", [], 0),
    (";".join("T%d|a=%d" % (i, i) for i in range(1, 10)), [("T%d" % i, "a=%d" % i) for i in range(1, 9)], 1),
    ("N" * 60 + "|a=1", [("N" * 47, "a=1")], 0),
    ("Long|" + LONG_SETTINGS + ";Short|b=2", [("Short", "b=2")], 1),
]

# (a window's totals at its start and end: frames, prep us, GPU us, pipeline waits us, shader waits us) -> (game frames,
# the GPU's total moved, gpu ms, prep ms, pipe ms, shader ms)
PARTS_CASES = [
    # (each total wrapped, or not, between the two reads; the GPU's did not move: -1)
    ([0xFFFFFFFE, 0xFFFFF000, 100, 0, 0xFFFFFFFF], [2, 0x3000, 100, 400, 3], (4, 0, -1, 4.096, 0.1, 0.001)),
    ([0, 0, 0, 0, 0], [100, 400000, 1200000, 0, 10000], (100, 1, 12.0, 4.0, 0.0, 0.1)),
    ([5, 6, 7, 8, 9], [5, 6, 7, 8, 9], (0, 0, -1, -1, -1, -1)),   # (no game frame: -1)
    ([10, 0, 0, 0, 0], [10, 500, 600, 7, 8], (0, 1, -1, -1, -1, -1)),
]


def one_line(text, head):
    start = text.find(head)
    check(start >= 0, "%s is missing" % head.rstrip(" {("))
    return text[start:text.index("\n", start) + 1]


def struct(text, name):
    m = re.search(r"typedef struct \{[^}]*\} %s;" % name, text)
    check(m, "the typedef %s is missing" % name)
    return m.group(0)


def build(cc, source, exe, extra=()):
    flags = subprocess.CREATE_NO_WINDOW | subprocess.BELOW_NORMAL_PRIORITY_CLASS if os.name == "nt" else 0
    run = subprocess.run([cc, "-std=gnu11", "-O1", "-Wall", "-Wextra", "-Werror", str(source), "-o", str(exe), "-lm", *extra],
                         creationflags=flags, capture_output=True, text=True, timeout=180)
    check(run.returncode == 0, "%s does not compile:\n%s%s" % (source.name, run.stdout, run.stderr))


def run_exe(exe, args=(), stdin="", env=None):
    flags = subprocess.CREATE_NO_WINDOW | subprocess.BELOW_NORMAL_PRIORITY_CLASS if os.name == "nt" else 0
    run = subprocess.run([str(exe), *args], input=stdin, env=env, creationflags=flags, capture_output=True, timeout=120,
                         encoding="utf-8")
    check(run.returncode == 0, "%s %s failed:\n%s" % (exe.name, " ".join(args), run.stderr[-3000:]))
    return run.stdout


def trials_compiled(cc, src):
    """parse_trials, trial_at and parts_of, cut out and compiled"""
    decls = "#define MAX_TRIALS %s\n" % re.search(r"#define MAX_TRIALS (\d+)", src).group(1)
    tot = re.search(r"enum \{ TOT_FRAMES, TOT_PREP, TOT_GPU, TOT_PIPE, TOT_SHADER, TOT_N \};", src)
    check(tot, "the renderer's totals are read in HOS_OPT_BENCH_*'s order: TOT_FRAMES, TOT_PREP, TOT_GPU, TOT_PIPE, TOT_SHADER")
    decls += tot.group(0) + "\n" + struct(src, "Parts") + "\n" + struct(src, "Trial") + "\n"
    funcs = "".join([function(src, "static int parse_trials(const char *s, Trial *out, int max, int *dropped) {"),
                     one_line(src, "static int trial_at(int k, int n, int measured) {"),
                     one_line(src, "static uint32_t total_change(uint32_t from, uint32_t to) {"),
                     one_line(src, "static double per_frame_ms(uint32_t us, uint32_t frames) {"),
                     function(src, "static Parts parts_of(const uint32_t a[TOT_N], const uint32_t z[TOT_N]) {")])
    with tempfile.TemporaryDirectory(prefix="bench-trials-") as tmp:
        c, exe = Path(tmp) / "bench_trials.c", Path(tmp) / "bench_trials.exe"
        c.write_text(TRIALS_HARNESS.replace("@DECLS@", decls).replace("@FUNCS@", funcs), encoding="utf-8")
        build(cc, c, exe)
        parsed = run_exe(exe, ["parse"], "".join(v + "\n" for v, _, _ in TRIAL_CASES)).splitlines()
        order = run_exe(exe, ["order"]).splitlines()
        parts = run_exe(exe, ["parts"], "".join(" ".join(str(x) for x in a + z) + "\n" for a, z, _ in PARTS_CASES)).splitlines()

    check(parsed and parsed[0] == "0 0", "parse_trials(NULL): no trial, none left out, not %r" % parsed[:1])
    at, bad = 1, []
    for value, want, dropped in TRIAL_CASES:
        n, d = (int(x) for x in parsed[at].split())
        got = [tuple(line.split("\t")) for line in parsed[at + 1:at + 1 + n]]
        at += 1 + n
        if got != want or d != dropped:
            bad.append("%r: %s, %d left out; not %s, %d" % (value[:70], got, d, want, dropped))
    check(not bad, "parse_trials:\n  " + "\n  ".join(bad))
    check(at == len(parsed), "parse_trials printed more than its cases")

    for line in order:
        n, m, *ks = (int(x) for x in line.split())
        want = list(range(n)) if m % 2 == 0 else list(reversed(range(n)))
        check(ks == want, "trial_at, %d trials, scene measured %d: %s, not %s (asked order in the first, third ..., reversed "
              "in the second, fourth ...)" % (n, m, ks, want))
    check(len(order) == 8 * 4, "trial_at printed %d orders" % len(order))

    check(len(parts) == len(PARTS_CASES), "parts_of printed %d lines for %d cases" % (len(parts), len(PARTS_CASES)))
    for (a, z, want), line in zip(PARTS_CASES, parts):
        v = line.split()
        got = (int(v[0]), int(v[1])) + tuple(float(x) for x in v[2:])
        check(got[:2] == want[:2] and all(abs(g - w) < 1e-6 for g, w in zip(got[2:], want[2:])),
              "parts_of(%s, %s): %s, not %s" % (a, z, got, want))


# ---- the whole of host/hos_bench.c with a stand-in game and renderer (Windows: its windows.h and its own calls) ----

STUB_HOS_H = r"""
#pragma once
#include <stdint.h>
void hos_log(const char *fmt, ...);
void hos_log_flush(void);
int64_t hos_now_ns(void);
"""
STUB_PATHS_H = r"""
#pragma once
#include <windows.h>
static inline DWORD hos_game_path_a(char *buf, DWORD size) { (void)buf, (void)size; return 0; }
"""
# (the run: Link in play at once, each teleport loads for five frames; the renderer's totals start near their wrap, its
# frame time follows the settings in (DLSS 10 ms, AA off 15 ms, else 16.67 ms), and DLSS takes 2.5 s to go in; stdout says
# what the benchmark asked of it and each change of the panel's phase or words)
RUN_HARNESS = r"""
#include "@SRC@"
#include <stdarg.h>

static int64_t g_now = 5000000000LL;
int64_t hos_now_ns(void) { return g_now; }
void hos_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fputs("log: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}
void hos_log_flush(void) {}
void hos_hid_tap(const char *press) { (void)press; }
static int g_pushed, g_pushes;
void hos_hid_stick(int lx, int ly, int rx, int ry, int hold_ms) {
    (void)lx, (void)ly, (void)ry, (void)hold_ms;
    if (rx) g_pushed = 1, g_pushes++;
}
const char *rx_describe(void) { return "Test GPU (Vulkan 1.3.0)"; }
static int g_closed;
void hos_window_close(void) { g_closed = 1; }
const char *hos_user_dir = NULL;

static uint32_t tot[TOT_N] = {0xFFFFFF00u, 0xFFFF0000u, 0xFFFFF000u, 0u, 0xFFFFFFF0u};
static char text[1024], in_set[1024];
static size_t ntext;
static int state, pending, helpers_max, no_gpu;
static int known(const char *k) {
    return !strcmp(k, "dlss") || !strcmp(k, "resolution") || !strcmp(k, "anti-aliasing") || !strcmp(k, "texture_detail");
}
int rx_option(int id, int otherwise) {
    (void)otherwise;
    if (id == HOS_OPT_HELPERS_FORCE) return helpers_max;
    if (id >= HOS_OPT_BENCH_FRAMES && id <= HOS_OPT_BENCH_SHADER_US) return (int)tot[id - HOS_OPT_BENCH_FRAMES];
    if (id == HOS_OPT_BENCH_SET_STATE) return pending ? -2 : state;
    return 0;
}
void rx_option_set(int id, int v) {
    if (id == HOS_OPT_HELPERS_FORCE) {
        printf("HELPERS %d\n", v);
        return;
    }
    if (id == HOS_OPT_BENCH_SET_TEXT) {
        if (ntext + 1 < sizeof text) text[ntext++] = (char)v, text[ntext] = 0;
        return;
    }
    if (id != HOS_OPT_BENCH_SET_APPLY) return;
    if (v == 1) {
        char copy[1024], set[1024] = "";
        int taken = 0, bad = 0;
        snprintf(copy, sizeof copy, "%s", text);
        for (char *t = strtok(copy, ","); t; t = strtok(NULL, ",")) {
            char *eq = strchr(t, '=');
            if (!eq) {
                bad = 1;
                break;
            }
            *eq = 0;
            if (!known(t)) {
                bad = 1;
                break;
            }
            if (!strcmp(t, "texture_detail")) continue;   /* (a row that takes a restart: refused) */
            taken++;
            snprintf(set + strlen(set), sizeof set - strlen(set), "%s=%s,", t, eq + 1);
        }
        state = bad ? -1 : taken;
        if (!bad) snprintf(in_set, sizeof in_set, "%s", set);
        pending = strstr(in_set, "dlss=1") ? 250 : 5;
        printf("APPLY %s -> %d\n", text, state);
    } else if (v == 2) {
        in_set[0] = 0, state = 0, pending = 5;
        printf("BACK\n");
    }
    ntext = 0, text[0] = 0;
}
static int64_t frame_ns(void) {
    return strstr(in_set, "dlss=1") ? 10000000 : strstr(in_set, "anti-aliasing=0") ? 15000000 : 16666667;
}

int main(void) {
    helpers_max = getenv("FAKE_HELPERS") ? atoi(getenv("FAKE_HELPERS")) : 0;
    no_gpu = getenv("FAKE_NO_GPU") != NULL;
    hos_bench_init();
    int loading = 0, last_phase = -1, still = 0;
    char last_line[96] = "";
    for (long f = 0; f < 200000 && !g_closed; f++) {
        g_now += frame_ns();
        const int load = loading > 0;
        if (loading > 0) loading--;
        const int want = hos_bench_link(g_now, 0, "Field", load, 0);
        if (want >= 0) hos_bench_teleport_sent(want, 1), loading = 5, printf("TELEPORT %d\n", want);
        if (pending) pending--;
        tot[TOT_FRAMES] += 1, tot[TOT_PREP] += 4000, tot[TOT_SHADER] += 100;
        tot[TOT_GPU] += no_gpu ? 0 : strstr(in_set, "dlss=1") ? 6000 : 12000;
        g_pushed = 0;
        hos_bench_present(g_now);
        if (g_pushed && still) printf("PUSHED %s\n", last_line);
        MkwVkBench st;
        hos_bench_state(&st);
        if (st.phase != last_phase || strcmp(st.line, last_line)) printf("PHASE %d %d %s\n", st.phase, pending, st.line);
        last_phase = st.phase, still = st.line[0] != 0;
        snprintf(last_line, sizeof last_line, "%s", st.line);
    }
    hos_bench_closing();
    printf("END %d %d\n", g_closed, g_pushes);
    return 0;
}
"""

V1_SCENE = ["name", "avg", "low1", "low01", "frames", "seconds", "max_ms", "frametimes_ms"]
V2_PARTS = ["frame_ms", "gpu_ms", "prep_ms", "pipe_ms", "shader_ms"]
TRIALS_ENV = ("DLSS Quality|dlss=1,resolution=3;AA off|anti-aliasing=0;Textures|texture_detail=2;Nope|no_such_key=1;"
              "Broken|dlss")
# (each trial asked: its settings as sent, its frame rate, the GPU's ms, applied, the renderer's keys taken)
TRIALS_WANT = [("DLSS Quality", "dlss=1,resolution=3", 100.0, 6.0, True, 2), ("AA off", "anti-aliasing=0", 66.667, 12.0, True, 1),
               ("Textures", "texture_detail=2", 60.0, 12.0, False, 0), ("Nope", "no_such_key=1", 60.0, 12.0, False, -1)]
# (v1's form, byte for byte, once v2's additions are taken out: the run without trials, helpers or "pan")
V1_FORM = re.compile(r'\{"version":1,"stopped":false,"gpu":"Test GPU","seconds_per_scene":2\.0,"boot_seconds":\d+\.\d,'
                     r'"total_seconds":\d+\.\d,"file":0,"scenes":\[(\{"name":"Field [AB]","avg":\d+\.\d\d,"low1":-?\d+\.\d\d,'
                     r'"low01":-?\d+\.\d\d,"frames":\d+,"seconds":\d+\.\d{3},"max_ms":\d+\.\d\d,"frametimes_ms":\[[\d.,]*\]\},?)'
                     r'{2}\],"skipped":\[\],"settings":\{\}\}\n$')


def near(a, b, tol=0.05):
    return abs(a - b) <= tol


def bench_run(cc, src):
    """hos_bench.c whole, driven through two runs"""
    with tempfile.TemporaryDirectory(prefix="bench-run-") as tmp:
        tmp = Path(tmp)
        (tmp / "stub_hos.h").write_text(STUB_HOS_H, encoding="utf-8")
        (tmp / "stub_hos_paths.h").write_text(STUB_PATHS_H, encoding="utf-8")
        host = (ROOT / "host").as_posix()
        copy = src
        for was, now in (('#include "hos.h"', '#include "stub_hos.h"'), ('#include "hos_paths.h"', '#include "stub_hos_paths.h"'),
                         ('#include "hos_bench.h"', '#include "%s/hos_bench.h"' % host),
                         ('#include "../gpu/vk/vk_api.h"', '#include "%s/../gpu/vk/vk_api.h"' % host)):
            check(copy.count(was) == 1, "hos_bench.c includes %s once" % was)
            copy = copy.replace(was, now)
        (tmp / "hos_bench_under_test.c").write_text(copy, encoding="utf-8")
        c, exe = tmp / "bench_run.c", tmp / "bench_run.exe"
        c.write_text(RUN_HARNESS.replace("@SRC@", "hos_bench_under_test.c"), encoding="utf-8")
        build(cc, c, exe, ["-Wno-missing-field-initializers", "-luser32"])   # (B = {SRWLOCK_INIT}: its other fields 0)

        base = {k: v for k, v in os.environ.items() if not k.startswith("HOS_") and not k.startswith("FAKE_")}
        base.update(HOS_BENCH_SCENES="1001:Field A,1003:Field B", HOS_BENCH_SECONDS="2")
        with_trials = dict(base, HOS_BENCHMARK=str(tmp / "a.json"), HOS_BENCH_TRIALS=TRIALS_ENV, HOS_BENCH_TRIAL_SECONDS="2",
                           HOS_BENCH_HELPERS="1", FAKE_HELPERS="4")
        out_a = run_exe(exe, env=with_trials).splitlines()
        text_a = (tmp / "a.json").read_text(encoding="utf-8")
        out_b = run_exe(exe, env=dict(base, HOS_BENCHMARK=str(tmp / "b.json"), FAKE_NO_GPU="1")).splitlines()
        text_b = (tmp / "b.json").read_text(encoding="utf-8")

    # -- with the trials and the helper-thread test
    r = json.loads(text_a)
    check(list(r) == ["version", "stopped", "gpu", "seconds_per_scene", "boot_seconds", "total_seconds", "file", "scenes",
                      "skipped", "helper_test", "settings", "gpu_time", "trials_asked", "trial_seconds"],
          "the results' top level (v1's in order, then gpu_time, trials_asked, trial_seconds): %s" % list(r))
    check(r["version"] == 2 and r["stopped"] is False and r["gpu"] == "Test GPU" and r["gpu_time"] is True and
          r["trials_asked"] == 4 and r["trial_seconds"] == 2.0 and r["helper_test"] == {"threads": 4},
          "the results' top level: %s" % {k: r[k] for k in r if k != "scenes"})
    check([s["name"] for s in r["scenes"]] == ["Field A", "Field B"], "both scenes measured")
    for n, s in enumerate(r["scenes"]):
        where = "scene %s" % s["name"]
        check(list(s) == V1_SCENE + ["helpers"] + V2_PARTS + ["still", "trials", "trials_reversed"],
              "%s: v1's fields in order, then v2's: %s" % (where, list(s)))
        check(near(s["avg"], 60) and near(s["frame_ms"], 16.667, 0.002) and near(s["gpu_ms"], 12, 0.001) and
              near(s["prep_ms"], 4, 0.001) and s["pipe_ms"] == 0 and near(s["shader_ms"], 0.1, 0.001),
              "%s: the scene's own window a frame (16.667, GPU 12, prep 4 though each total wrapped, pipe 0, shader 0.1): %s"
              % (where, {k: s[k] for k in ["avg"] + V2_PARTS}))
        still = s["still"]
        check(list(still) == ["fps", "low1"] + V2_PARTS + ["frames"], "%s: the still view's fields: %s" % (where, list(still)))
        check(near(still["fps"], 60) and near(still["gpu_ms"], 12, 0.001) and 115 <= still["frames"] <= 125 and still["low1"] > 0,
              "%s: the still view: %s" % (where, still))
        check(s["trials_reversed"] is (n % 2 == 1), "%s: trials_reversed %s" % (where, s["trials_reversed"]))
        check([t["name"] for t in s["trials"]] == [w[0] for w in TRIALS_WANT], "%s: the trials in the order asked: %s"
              % (where, [t["name"] for t in s["trials"]]))
        # ((Triforce, 12-07) each trial with its own baseline: the still view just before it, its settings out (the first's
        # the still view itself), measured after the trial before it was put back (A B A C ...)
        for t, (name, _, fps, gpu, applied, taken) in zip(s["trials"], TRIALS_WANT):
            check(list(t) == ["name", "fps", "low1"] + V2_PARTS + ["frames", "applied", "taken", "base"],
                  "%s, %s: the trial's fields: %s" % (where, name, list(t)))
            base = t["base"]
            check(list(base) == ["fps", "low1"] + V2_PARTS + ["frames"] and near(base["fps"], 60) and
                  near(base["gpu_ms"], 12, 0.001) and 115 <= base["frames"] <= 125,
                  "%s, %s: its baseline, the still view with its settings out: %s" % (where, name, base))
            check(near(t["fps"], fps) and near(t["gpu_ms"], gpu, 0.001) and near(t["prep_ms"], 4, 0.001) and
                  t["applied"] is applied and t["taken"] == taken,
                  "%s, %s: %s (want %.2f fps, GPU %.1f ms, applied %s, taken %d)" % (where, name, t, fps, gpu, applied, taken))

    sent = [line for line in out_a if line.startswith(("APPLY ", "BACK", "HELPERS ", "TELEPORT "))]
    asked = ["APPLY %s -> %d" % (w[1], w[5]) for w in TRIALS_WANT]
    want = ["TELEPORT 1", "HELPERS 0", "HELPERS 1", "HELPERS -1"]
    for a in asked:
        want += [a, "BACK"]
    want += ["TELEPORT 3", "HELPERS 1", "HELPERS 0", "HELPERS -1"]
    for a in reversed(asked):
        want += [a, "BACK"]
    check(sent == want, "what the run asked of the game and the renderer, in order:\n  %s\nnot\n  %s"
          % ("\n  ".join(sent), "\n  ".join(want)))
    check(not [line for line in out_a if line.startswith("PUSHED")], "the camera is pushed through the still view or a "
          "trial: %s" % [line for line in out_a if line.startswith("PUSHED")][:3])
    measured = [line.split(" ", 3) for line in out_a if line.startswith("PHASE 4 ")]
    testing = [m for m in measured if len(m) > 3 and m[3].startswith("Testing ")]
    check(len(testing) == 8 and all(m[2] == "0" for m in testing),
          "each trial measured once the renderer said its settings were in (state >= 0): %s" % testing)
    # ((Triforce, 12-07) A B A C ...: each scene's windows after its own, the still view and a trial in turn
    windows = [m[3] for m in measured if len(m) > 3 and (m[3].startswith("Testing ") or m[3].endswith("the camera still"))]
    turns = ["Field A, the camera still", "Testing"] * 4 + ["Field B, the camera still", "Testing"] * 4
    check(len(windows) == len(turns) and all(w.startswith(t) for w, t in zip(windows, turns)),
          "the still view before each trial (its own baseline):\n  %s" % "\n  ".join(windows))
    lines = {line.split(" ", 3)[3] for line in out_a if line.startswith("PHASE ") and len(line.split(" ", 3)) > 3}
    check({"Field A, the camera still", "Field B, the camera still", "Testing DLSS Quality…", "Testing Nope…"} <= lines,
          "the panel's words: %s" % sorted(lines))
    end = out_a[-1].split()
    check(end[0] == "END" and end[1] == "1" and int(end[2]) > 0, "the run ends with the game closed: %s" % out_a[-1])

    # -- without trials, helpers or GPU time: v1's form and the v2 figures after it
    r = json.loads(text_b)
    check(list(r) == ["version", "stopped", "gpu", "seconds_per_scene", "boot_seconds", "total_seconds", "file", "scenes",
                      "skipped", "settings", "gpu_time", "trials_asked"], "without trials, the top level: %s" % list(r))
    check(r["gpu_time"] is False and r["trials_asked"] == 0, "without timestamps: gpu_time false; no trials asked")
    for s in r["scenes"]:
        check(list(s) == V1_SCENE + V2_PARTS, "without trials, a scene's fields: %s" % list(s))
        check(s["gpu_ms"] == -1 and near(s["prep_ms"], 4, 0.001) and near(s["frame_ms"], 16.667, 0.002),
              "without timestamps the GPU's figure is -1: %s" % {k: s[k] for k in V2_PARTS})
    check(not [line for line in out_b if line.startswith(("APPLY", "BACK", "HELPERS", "PUSHED"))] and
          not [line for line in out_b if line.startswith("PHASE ") and line.split(" ", 3)[3:] != [""]],
          "without trials nothing is asked of the renderer's menu and the panel has no words of theirs")
    check(int(out_b[-1].split()[2]) > 0, "without trials the camera still turns")
    v1 = re.sub(r',"frame_ms":-?\d+\.\d{3},"gpu_ms":-?\d+\.\d{3},"prep_ms":-?\d+\.\d{3},"pipe_ms":-?\d+\.\d{3},'
                r'"shader_ms":-?\d+\.\d{3}\}', "}", text_b)
    v1 = v1.replace('"version":2,', '"version":1,').replace(',"gpu_time":false,"trials_asked":0}', "}")
    check(V1_FORM.match(v1), "v1's fields, their order and their form, once v2's additions are taken out:\n" + v1[:600])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="clang")
    args = parser.parse_args()

    src = (ROOT / "host" / "hos_bench.c").read_text(encoding="utf-8")
    pan = re.search(r"#define PAN (\d+)", src)
    check(pan and int(pan.group(1)) == PAN, "PAN is the right stick at 35% (11469)")

    parse = function(src, "static int bench_pan(const char *e, int *rejected) {")
    got = compiled(args.cc, parse)
    want = [(PAN, 0)] + [(p, r) for _, p, r in CASES]
    check(len(got) == len(want), "the harness printed %d results for %d values" % (len(got), len(want)))
    bad = ["%s: %s, not %s" % (v, g, w) for v, g, w in zip(["(unset)"] + [repr(c[0]) for c in CASES], got, want) if g != w]
    check(not bad, "bench_pan (push, rejected):\n  " + "\n  ".join(bad))

    init = function(src, "void hos_bench_init(void) {")
    for s in ('const char *pan = getenv("HOS_BENCH_PAN");', "B.pan = bench_pan(pan, &B.pan_rejected);",
              "B.pan_set = pan && *pan;"):
        check(s in init, "hos_bench_init: %r" % s)
    check(init.find("B.pan_set =") < init.find("B.on = 1;"), "B.pan is set before the benchmark turns on")
    check('"1001:Hyrule Field,1003:Castle Town Market,1000:Kokiri Forest,1007:Lake Hylia"' in init,
          "the default scenes are the four the docs row names")
    check("int pan;" in src and "int pan_set, pan_rejected;" in src, "the benchmark's state has pan, pan_set, pan_rejected")

    # every push: the prototype aside, two, each of B.pan; in the present, one in the settling and one in the measuring
    pushes = [a for a in re.findall(r"\bhos_hid_stick\(([^;]*)\);", src) if "int lx" not in a]
    check(len(pushes) == 2, "two stick pushes (settling, measuring), found %d: %s" % (len(pushes), pushes))
    check(all([x.strip() for x in a.split(",")][2] == "B.pan" for a in pushes), "every stick push uses B.pan, found %s" % pushes)
    present = function(src, "void hos_bench_present(int64_t now) {")
    marks = ["case MKWVK_BENCH_BOOT:", "case MKWVK_BENCH_TRAVEL:", "case MKWVK_BENCH_SETTLE:", "case MKWVK_BENCH_MEASURE:",
             "default:"]
    at = [present.find(m) for m in marks]
    check(all(i >= 0 for i in at) and at == sorted(at), "hos_bench_present has its phases in order: %s" % marks)
    for (a, b), n in zip(zip(at, at[1:]), (0, 0, 1, 1)):
        found = present[a:b].count("hos_hid_stick(")
        check(found == n, "%s pushes the stick %d times, not %d" % (present[a:a + 40].split(":")[0], found, n))

    # the push in force, once with the start's line when the variable is set; and the results' "pan"
    told = present[present.find("if (!told) {"):present.find("switch (B.phase)")]
    check("if (B.pan_set) {" in told, "the start's line is followed by the push when HOS_BENCH_PAN is set")
    for s in ('"benchmark: HOS_BENCH_PAN=%.40s is not a percent from 0 to 100: the right stick at 35%%, as unset"',
              '"benchmark: HOS_BENCH_PAN=%.40s: the right stick at %.2f%% (%d of 32767)"'):
        check(s in told, "the start logs %s" % s)
    results = function(src, "static void write_results(int stopped) {")
    check(r'if (B.pan_set) fprintf(f, ",\"pan\":%.2f", B.pan * 100.0 / 32767.0);' in results,
          'the results have "pan" when HOS_BENCH_PAN is set')

    docs = (ROOT / "docs" / "development.md").read_text(encoding="utf-8")
    row = docs.find("| `HOS_BENCH_PAN=<percent>` |")
    check(row >= 0, "docs/development.md has the HOS_BENCH_PAN row")
    check(docs.find("### Time and profiles") < row < docs.find("### The GPU"), "the row is under Time and profiles")
    text = docs[row:docs.index("\n", row)]
    for s in ("`HOS_BENCHMARK=<results.json>`", "`HOS_BENCH_SECONDS`", "`HOS_BENCH_SCENES=<action>:<name>,...`",
              "unset: Hyrule Field, the Market, Kokiri Forest and Lake Hylia", "one view per scene",
              "about 18 s at Camera speed 100", "dead zone", "not a number (`nan` too)", "`benchmark: HOS_BENCH_PAN=`", '`"pan"`'):
        check(s in text, "the HOS_BENCH_PAN row says %s" % s)
    print("ok: HOS_BENCH_PAN")

    # ((Triforce, 12-07) results version 2 and the live trials
    trials_compiled(args.cc, src)
    init = function(src, "void hos_bench_init(void) {")
    for s in ('getenv("HOS_BENCH_TRIALS")', "B.ntrials = parse_trials(trials, B.trials, MAX_TRIALS, &B.trials_dropped);",
              'getenv("HOS_BENCH_TRIAL_SECONDS")', "B.trial_seconds = tsec && atof(tsec) >= 1 ? atof(tsec) : 5;"):
        check(s in init, "hos_bench_init: %r" % s)
    check(init.find("B.ntrials =") < init.find("B.on = 1;"), "the trials are read before the benchmark turns on")
    api = (ROOT / "gpu" / "vk" / "vk_api.h").read_text(encoding="utf-8")
    for s in ("enum { HOS_OPT_BENCH_FRAMES = 434, HOS_OPT_BENCH_PREP_US, HOS_OPT_BENCH_GPU_US, HOS_OPT_BENCH_PIPE_US, "
              "HOS_OPT_BENCH_SHADER_US };", "enum { HOS_OPT_BENCH_SET_TEXT = 439, HOS_OPT_BENCH_SET_APPLY, HOS_OPT_BENCH_SET_STATE };",
              "#define MKWVK_API_VERSION 27"):
        check(s in api, "gpu/vk/vk_api.h: %s" % s)
    check(not re.search(r"= 4(3[4-9]|4[01])\b", api.replace("HOS_OPT_BENCH_FRAMES = 434", "").replace("HOS_OPT_BENCH_SET_TEXT = 439", "")),
          "434 to 441 are the benchmark's alone")
    replay = (ROOT / "gpu" / "vk" / "vk_replay.cpp").read_text(encoding="utf-8")
    check("if ((id >= HOS_OPT_BENCH_FRAMES && id <= HOS_OPT_BENCH_SHADER_US) || id == HOS_OPT_BENCH_SET_STATE) return "
          "menu_bench_option(id);" in replay, "the renderer's option read answers the benchmark's reads (menu_bench_option)")
    menu = (ROOT / "gpu" / "vk" / "vk_menu.cpp").read_text(encoding="utf-8")
    totals = function(menu, "int menu_bench_option(int id) {")
    for s in ("game_frames.load(", "prof_ns[PROF_SUBMIT] + prof_ns[PROF_PRESENT]", "gpu_time_busy_ns()", "draw_wait_split(&pipe_us, &shader_us);"):
        check(s in totals, "menu_bench_option reads the Full overlay's totals: %s" % s)
    rows = function(menu, "int bench_rows_set(const std::string& text) {")
    in_order(rows, ["bench_rows_held.store(true", "row_set_to(i, p.value, false)", 'menu_apply("a benchmark trial");'],
             "a trial's rows: held first (save holds off), set as the menu sets them, Apply as the options' Apply")
    check('why = "it takes a restart";' in rows, "a row that takes a restart is refused")
    back = function(menu, "int bench_rows_back() {")
    in_order(back, ["row_set_to(h->row, h->value, false)", "opts = bench_opts_was", 'menu_apply("a benchmark trial put back");',
                    "bench_rows_held.store(false"], "put back: walked back, then as the trial began, applied while still held")
    in_order(function(menu, "void save() {"), ["if (bench_rows_held.load(std::memory_order_acquire)) {", "return;", "lang_store();"],
             "save holds off while a trial's rows are in, before it writes anything")
    in_order(function(menu, "void menu_tick() {"), ["std::lock_guard<std::recursive_mutex> bridge_lk(menu_mu);", "merged_sync();",
                                                    "bench_set_tick();"], "the trials' request is taken at the menu's tick, under menu_mu")
    if os.name == "nt":
        bench_run(args.cc, src)
    else:
        print("note: the whole of hos_bench.c is run on Windows only (its windows.h and its calls)")
    row = docs.find("| `HOS_BENCH_TRIALS=")
    check(docs.find("### Time and profiles") < row < docs.find("### The GPU"), "docs/development.md has the HOS_BENCH_TRIALS row, "
          "under Time and profiles")
    text = docs[row:docs.index("\n", row)]
    for s in ("`HOS_BENCH_TRIAL_SECONDS`", '`"still"`', '`"trials"`', '`"applied"`', '`"gpu_time"`', "`frame_ms`", "`gpu_ms`",
              "`prep_ms`", "`pipe_ms`", "`shader_ms`", "never saved", "restart"):
        check(s in text, "the HOS_BENCH_TRIALS row says %s" % s)
    print("ok: results version 2 and the live trials (HOS_BENCH_TRIALS)")


if __name__ == "__main__":
    main()
