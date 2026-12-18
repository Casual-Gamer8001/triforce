"""A Frame rate cap above 60 steps the game by the frames' own time, so the game is not sped up.

The engine's rate is a whole number of display intervals, 60 at most, and it puts 60 back over a higher one: with only the
rate raised, every frame above 60 fps still stepped 1/60 s. nx2/oot_patches.py puts the host's measured frame time
(hos_frame_seconds_bits) at the engine's two step divides, and host/nn_vi.c realtime_step publishes it while the cap is above
60 and the hook is in the build. At a cap of 60 the bits stay 0 and the lifted code runs as shipped; a game version whose
code differs keeps its own code and the build goes on with a warning. With HOS_STEP_STEADY=1 (host/step_steady.h,
tests/test_step_steady.py) the frames' jittered times at a cap of 120 give exactly its period, and at 60 the engine's rate
stays 60.

python -I -B tests/test_frame_rate_cap_step.py [--cc gcc]
"""
import argparse
import contextlib
import io
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "gcc"]

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "nx2"))
import oot_patches  # noqa: E402

# (the shape of the two lifted functions: a float divide whose result goes to v8 in the frame's step and to v0 in the global one)
DIVIDE = ("    {uint64_t _a=0,_b=0,_z,_v;memcpy(&_a,c->vreg[1],4);memcpy(&_b,c->vreg[0],4);_z=(_a^_b)&0x80000000ULL;\n"
          "    (void)_z;\n" + oot_patches.STEP_OLD + "\n")
LIFTED = ('#include "a64.h"\n'
          "void f_80706be0(Ctx *__restrict A64_NOESC c) {\n" + DIVIDE % 8 + "}\n"
          "void f_80706f00(Ctx *__restrict A64_NOESC c) {\n" + DIVIDE % 3 + "}\n"
          "void f_83b6ea90(Ctx *__restrict A64_NOESC c) {\n" + DIVIDE % 0 + "}\n"
          "void f_83b6eb30(Ctx *__restrict A64_NOESC c) {\n}\n")


def block(source, marker):
    start = source.index(marker)
    return source[start:start + re.search(r"^}", source[start:], re.M).end()]


def check(cond, what):
    if not cond:
        raise SystemExit("FAIL: " + what)


FIXTURE = r'''#define _CRT_SECURE_NO_WARNINGS
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "step_steady.h"
#include "movie_pace.h"   /* ((Triforce, 11-22, PRESENT-30) realtime_step goes by pace_fps: the cap here, no movie plays) */
#include "n64_pace.h"     /* ((Triforce, N64 Classic) and no rate of N64 Classic's: n64_rate stays 0 */
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
static int64_t pace_period_ns;   /* (the period the presents are paced by: hos_vi_native_presented) */
static int movie_raise;          /* (nn_vi.c's, set once a present by movie_pace_decide: tests/test_movie_pace.py) */
static int n64_rate;             /* ((Triforce, N64 Classic) nn_vi.c's, set beside it: tests/test_n64_pace.py) */
static uint8_t guest[0x4000];
#define GP(a) ((void *)(guest + (a)))
#define MOD 0x1000u
static void hos_log(const char *fmt, ...) { (void)fmt; }
int rx_option(int id, int otherwise) { (void)id; return otherwise; }
static int holds_now;   /* ((Triforce VR) host/vr_game.c vr_holds_time: Stereo Balanced's hold, the "hold" modes alone) */
static int vr_holds_time(void) { return holds_now; }
static void vr_update_step(double s) { (void)s; }
static int64_t now = 1000000000LL;
int64_t hos_now_ns(void) { return now; }   /* ((Triforce VR, 12-18) nn_vi.c hos_vi_hold_turn: an update's turn, when */
int hos_ini_option(const char *key, int otherwise) { (void)key; return otherwise; }
enum { HOS_OPT_DISPLAY_CAP = 60 };   /* (gpu/vk/vk_api.h: Monitor's rate, tests/test_fps_cap_monitor.py) */
enum { HOS_OPT_FPS_CAP_ROW = 342 };   /* ((Triforce) gpu/vk/vk_api.h: the cap's row in play, host/nn_vi.c fps_row_asked) */
static volatile int fps_row_asked = -100;
enum { HOS_OPT_EVIL_HD = 420 };   /* ((Triforce) Evil HD's render distance: host/evil_hd.c, tests/test_evil_hd_foliage.py) */
void hos_evil_hd_tick(int row) { (void)row; }
/* ((Triforce, 11-26) the Render resolution as the menu applies it, each present: none answered here (host/res_follow.h) */
enum { HOS_OPT_RES_HELD = 431 };
#include "res_follow.h"
int hos_rt_pool_pinned(void) { return 0; }
void rx_option_set(int id, int value) { (void)id; (void)value; }
static volatile long long presents;
volatile uint64_t hos_gfx_module = MOD;
volatile int hos_fixed_resolution, hos_dynres_runs;
volatile uint32_t hos_fixed_scale_bits;
volatile float hos_text_scale;
volatile int hos_text_read_aloud;   /* ((Triforce, 12-04) host/nn_vi.c: the sages' words read aloud */
volatile uint64_t hos_step_probe, hos_res_module;
volatile uint32_t hos_frame_seconds_bits;
static volatile int step_pace;   /* (host/nn_vi.c's, which realtime_step notes its pace in: tests/test_frame_carry_cap60.py) */
@HOST@
static uint64_t a64_fpx_div32_div32(void *c, uint64_t a, uint64_t b) {
    float x, y; uint32_t w;
    (void)c; memcpy(&x, &a, 4); memcpy(&y, &b, 4); x /= y; memcpy(&w, &x, 4);
    return w;
}
/* (the lifted divide with the hook: base / nominal, or base * the frame's seconds) */
static float lifted_step(float base, float nominal) {
    void *c = 0; uint64_t _a = 0, _b = 0, _v; float r;
    memcpy(&_a, &base, 4); memcpy(&_b, &nominal, 4);
@HOOK@
    memcpy(&r, &_v, 4);
    return r;
}
static float frames(int n, double seconds) {   /* (n presents that far apart: the seconds the hook is given, 0 when off) */
    float f;
    uint32_t bits;
    for (int i = 0; i < n; i++) now += (int64_t)(seconds * 1e9), realtime_step(now);
    bits = hos_frame_seconds_bits;
    memcpy(&f, &bits, 4);
    return bits ? f : 0.0f;
}
static int near(float a, double b) { return a > b * 0.999 && a < b * 1.001; }
int main(int argc, char **argv) {
    int *limit = (int *)GP(MOD + 0xfc), *rate = (int *)GP(MOD + 0x2c8);
    const char *mode = argc > 1 ? argv[1] : "";
    *limit = 60, *rate = 60;
    hos_step_probe = strcmp(mode, "no hook") ? 0x2000 : 0;   /* (the lifted code sets it when the hook is in the build) */
    realtime_step(now);
    if (!strcmp(mode, "cap 120")) {
        CHECK(near(frames(72000, 1.0 / 120), 1.0 / 120) && *rate == 60 && *limit == 120);   /* (the rate stays the engine's) */
        CHECK(near(lifted_step(60.0f, (float)*rate), 0.5) && near(lifted_step(30.0f, (float)*rate), 0.25));   /* (half a 60th a frame) */
        CHECK(near(frames(10, 1.0 / 40), 1.0 / 40) && *rate == 40 && near(lifted_step(60.0f, (float)*rate), 1.5));
        CHECK(near(frames(10, 1.0 / 1000), 1.0 / 240));   /* (the shortest step) */
        CHECK(near(frames(10, 0.2), step_most() / 60.0));  /* (the longest: HOS_STEP_MOST) */
    } else if (!strcmp(mode, "cap 60")) {
        CHECK(frames(72000, 1.0 / 120) == 0.0f && *rate == 60 && *limit == 60);
        /* A long unpaced stretch must repay only bounded debt, including the five-frame smoothing transition. */
        int recovered = 0;
        for (int i = 0; i < 24; i++) {
            CHECK(frames(1, 1.0 / 40) == 0.0f && *rate >= 15 && *rate <= 60);
            if (*rate == 40) { recovered = 1; break; }
        }
        CHECK(recovered && lifted_step(60.0f, (float)*rate) == 1.5f);
    } else if (!strcmp(mode, "steady 120")) {   /* (HOS_STEP_STEADY=1: jittered frames at the cap give its period exactly) */
        pace_period_ns = 1000000000LL / 120;
        frames(60, 1.0 / 120);
        for (int i = 0; i < 2000; i++) CHECK(frames(1, (1.0 + (i % 3 - 1) * 0.012) / 120) == (float)(pace_period_ns / 1e9));   /* (the period in whole ns) */
        CHECK(*rate == 60 && *limit == 120);
    } else if (!strcmp(mode, "steady 60")) {   /* (and at 60 the engine's rate stays 60) */
        pace_period_ns = 1000000000LL / 60;
        frames(60, 1.0 / 60);
        for (int i = 0; i < 2000; i++) CHECK(frames(1, (1.0 + (i % 3 - 1) * 0.012) / 60) == 0.0f && *rate == 60);
    } else if (!strncmp(mode, "hold", 4)) {
        /* ((Triforce VR, 12-18) Stereo Balanced's hold: the updates alternate the shortest step and the two frames' time. An
           update's camera (hos_vi_hold_turn: the update has read the kind handed over) hands the other kind over at once, and the
           presents hand the same kind over again while the updates turn it; without a turn for 250 ms, and with
           HOS_VR_HOLD_BY_UPDATE=0 ("hold by presents"), it is turned at each present as before. Turned at each present, two
           presents between two updates gave the second the first's kind (with Threaded rendering: the eyes' pictures out of turn) */
        const int by = !strcmp(mode, "hold");
        const double s = 1.0 / 120, held = 1.0 / 240, two = 2 * s - held;
        frames(72, s);
        holds_now = 1;
        CHECK(near(frames(1, s), s) && near(frames(1, s), held) && near(frames(1, s), two));   /* (no turn yet: at each present) */
        hos_vi_hold_turn();   /* an update has read the two frames' time */
        CHECK(near(frames(0, s), by ? held : two));
        CHECK(near(frames(1, s), held) && near(frames(1, s), by ? held : two));   /* (two presents before the next update) */
        hos_vi_hold_turn();   /* it has read the held one */
        CHECK(by ? near(frames(0, s), two) && near(frames(1, s), two) && near(frames(1, s), two) : 1);
        frames(40, s);   /* (a third of a second without a turn: at each present again) */
        const float x = frames(1, s), y = frames(1, s);
        CHECK((near(x, held) && near(y, two)) || (near(x, two) && near(y, held)));
        holds_now = 0;
        CHECK(near(frames(1, s), s));
        hos_vi_hold_turn();   /* (the hold off: an update hands nothing over) */
        CHECK(near(frames(0, s), s));
    } else {   /* (HOS_FPS_STEP=0, or a lift without the hook: the rate up to the cap, as before) */
        CHECK(frames(10, 1.0 / 120) == 0.0f && *rate == 120 && *limit == 120);
        CHECK(lifted_step(60.0f, 60.0f) == 1.0f);
    }
    printf("PASS: %s\n", mode);
    return 0;
}
'''


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default="gcc")
    a = p.parse_args()

    out, n = oot_patches.patch_frame_seconds(LIFTED)
    check(n == 2 and out.count("hos_frame_seconds_bits; if (_hs)") == 2, "the hook is not at both step divides once")
    check(out.count("hos_step_probe = c->x[19];") == 1, "the frame's step does not tell the host the hook is there")
    check(out.startswith('#include "a64.h"\n' + oot_patches.STEP_DECL), "the lifted file does not declare the host's values")
    other = out[out.index("void f_80706f00"):out.index("void f_83b6ea90")]
    check("hos_" not in other, "a function between the two was patched")
    hook = oot_patches.STEP_HOOK.split("\n")[1] + "\n"
    back = out.replace(oot_patches.STEP_DECL, "", 1).replace("\n    hos_step_probe = c->x[19];", "").replace(hook, "")
    check(back == LIFTED, "more than the hook changed")
    check(oot_patches.unpatch_frame_seconds(out) == LIFTED, "taking the hook out does not give the lift's text back")
    altered = out.replace("a64_vset64(c->vreg[8],_v);}", "a64_vset64(c->vreg[9],_v);}")   # (a hook this version does not know)
    kept = oot_patches.unpatch_frame_seconds(altered)
    check(kept.count(oot_patches.STEP_MARK) == 1 and oot_patches.STEP_DECL in kept, "a hook left in the file lost its declarations")
    check(oot_patches.patch_frame_seconds(out) == (out, 0), "a second run changed a patched file")
    one, n1 = oot_patches.patch_frame_seconds(LIFTED[:LIFTED.index("void f_83b6ea90")])   # (the other site in another chunk)
    check(n1 == 1 and one.count("hos_frame_seconds_bits; if (_hs)") == 1, "one site in a file is not patched")
    twice = LIFTED.replace("}\nvoid f_83b6eb30", DIVIDE % 0 + "}\nvoid f_83b6eb30")   # (another game version: two divides)
    check(oot_patches.patch_frame_seconds(twice)[1] == 1 and "void f_83b6ea90" in twice, "a different function was patched")
    with tempfile.TemporaryDirectory(prefix="cap-step-") as tmp:
        missing = LIFTED.replace("f_80706be0", "f_80706be4")
        (Path(tmp) / "code_000.c").write_text(missing, encoding="utf-8", newline="")
        log = io.StringIO()
        with contextlib.redirect_stdout(log):
            oot_patches.apply(tmp)
        check("WARNING: the frame's time was found at 1 of 2 step divides, none patched" in log.getvalue(),
              "no warning for a missing divide")
        check((Path(tmp) / "code_000.c").read_text(encoding="utf-8") == missing, "one divide alone was left patched")
        # (the two divides in two files, as in the game: both made. Then one file lifted again with other code and a second run,
        # which must not leave the first file's hook on its own)
        two = LIFTED.index("void f_83b6ea90")
        files = [Path(tmp) / "code_000.c", Path(tmp) / "code_001.c"]
        files[0].write_text(LIFTED[:two], encoding="utf-8", newline="")
        files[1].write_text('#include "a64.h"\n' + LIFTED[two:], encoding="utf-8", newline="")
        with contextlib.redirect_stdout(io.StringIO()):
            oot_patches.apply(tmp)
        check([f.read_text(encoding="utf-8").count(oot_patches.STEP_MARK) for f in files] == [1, 1], "apply did not patch both divides")
        files[1].write_text('#include "a64.h"\n' + LIFTED[two:].replace("vreg[0],_v);}", "vreg[2],_v);}"), encoding="utf-8", newline="")
        log = io.StringIO()
        with contextlib.redirect_stdout(log):
            oot_patches.apply(tmp)
        check("none patched" in log.getvalue() and files[0].read_text(encoding="utf-8") == LIFTED[:two],
              "a second run left one divide's hook from the first")

    vi = (ROOT / "host" / "nn_vi.c").read_text(encoding="utf-8")
    # ((Triforce VR, 12-18) Stereo Balanced's hold between realtime_rate and realtime_step: the step's hand-over and the hold
    # the game's updates turn, host/vr_game.c hos_vr_camera turning it at each update's camera)
    hold = vi[vi.index("/* (realtime_step's step for the game's threads"):vi.index("static void realtime_step(")]
    check("void hos_vi_hold_turn(void) {" in hold and 'getenv("HOS_VR_HOLD_BY_UPDATE")' in hold,
          "nn_vi.c has no hold turned by the game's updates")
    game = (ROOT / "host" / "vr_game.c").read_text(encoding="utf-8")
    check("if (took > 0) hos_vi_hold_turn();" in block(game, "void hos_vr_camera(Ctx *c) {"),
          "host/vr_game.c does not turn the hold at each update's camera")
    check("| `HOS_VR_HOLD_BY_UPDATE=0`" in (ROOT / "docs" / "development.md").read_text(encoding="utf-8"),
          "docs/development.md has no row for HOS_VR_HOLD_BY_UPDATE")
    host = "\n".join([block(vi, m) for m in ("static float text_scale(", "static int fps_cap_of(", "static int fps_max(void) {",
                                             "static int pace_fps(void) {", "static int step_most(", "static int realtime_rate(")]
                     + [hold, block(vi, "static void realtime_step(")])
    fixture = FIXTURE.replace("@HOST@", host).replace("@HOOK@", "\n".join(oot_patches.STEP_HOOK.split("\n")[:2]))
    with tempfile.TemporaryDirectory(prefix="cap-step-") as tmp:
        c = Path(tmp) / "fixture.c"
        exe = Path(tmp) / "fixture.exe"
        c.write_text(fixture, encoding="utf-8")
        subprocess.run([a.cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "host"), str(c), "-o", str(exe), "-lm"],
                       check=True)
        for mode, cap, step in (("cap 120", "120", None), ("cap 60", None, None), ("step off", "120", "0"), ("no hook", "120", None),
                                ("steady 120", "120", None), ("steady 60", None, None), ("hold", "120", None),
                                ("hold by presents", "120", None)):
            env = {k: v for k, v in os.environ.items() if not k.startswith("HOS_")}
            if cap:
                env["HOS_FPS_MAX"] = cap
            if step:
                env["HOS_FPS_STEP"] = step
            env["HOS_STEP_STEADY"] = "1" if mode.startswith("steady") else "0"   # (on by default since 11-15: the old modes ask for the old step)
            if mode == "hold by presents":
                env["HOS_VR_HOLD_BY_UPDATE"] = "0"
            subprocess.run([str(exe), mode], env=env, check=True)


if __name__ == "__main__":
    main()
