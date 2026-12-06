"""The Frame generation method and multiplier rules (gpu/vk/merged_rows.h): the two saved numbers, the conversion of an older
file's frame_generation, frame_generation_by and dlss_frame_generation into them, the new keys winning, the run-time values the
renderer reads, the clamp when the method changes, and what the rows show where a method is not offered. Plain functions: no
game, no GPU.

python -I -B tests/test_framegen_method.py [--cxx g++]
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "g++"]

ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r"""
#include <cstdio>
#include <initializer_list>
#include "@ROOT@/gpu/vk/merged_rows.h"

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); return 1; } } while (0)
using namespace mkwvk::merged_rows;

struct Run { int framegen, by, dlssg; };
static Run runtime(Method m, int mult) { Run r{}; method_runtime(m, mult, r.framegen, r.by, r.dlssg); return r; }
static Method conv_m(int fg, int by, int dlssg) { return fg_convert(fg, by, dlssg).method; }
static int conv_x(int fg, int by, int dlssg) { return fg_convert(fg, by, dlssg).mult; }

int main() {
    /* the numbers and defaults */
    CHECK(FGM_OFF == 0 && FGM_TRIFORCE == 1 && FGM_FSR3 == 2 && FGM_FSR4 == 3 && FGM_DLSS == 4);
    CHECK(FGX_AUTO == 1 && FGX_MAX == 8 && kMethodDefault == 0 && kMultDefault == 1);

    /* Behaviour 6, row by row; frame_generation_by missing is -1 */
    for (int by : {-1, 0, 1}) {
        for (int dlssg = 1; dlssg <= 3; dlssg++)
            for (int fg = 0; fg <= 9; fg++)
                CHECK(conv_m(fg, by, dlssg) == FGM_DLSS && conv_x(fg, by, dlssg) == dlssg + 1);
        CHECK(conv_m(0, by, 0) == FGM_OFF && conv_x(0, by, 0) == FGX_AUTO);
        CHECK(conv_m(1, by, 0) == (by == 1 ? FGM_FSR3 : FGM_TRIFORCE) && conv_x(1, by, 0) == FGX_AUTO);
        for (int fg = 2; fg <= 8; fg++)
            CHECK(conv_m(fg, by, 0) == (by == 1 ? FGM_FSR3 : FGM_TRIFORCE) && conv_x(fg, by, 0) == fg);
        CHECK(conv_m(9, by, 0) == FGM_FSR4 && conv_x(9, by, 0) == FGX_AUTO);
    }
    /* dlssg 2 with frame_generation 5: DLSS 3x */
    CHECK(conv_m(5, 0, 2) == FGM_DLSS && conv_x(5, 0, 2) == 3);
    /* a dlss value out of 1 to 3 is no DLSS (the row ignored it); out-of-range frame_generation is clamped */
    CHECK(conv_m(4, 1, 0) == FGM_FSR3 && conv_m(4, 1, 4) == FGM_FSR3 && conv_m(4, 1, -1) == FGM_FSR3);
    CHECK(conv_m(12, 0, 0) == FGM_FSR4 && conv_m(-3, 0, 0) == FGM_OFF);

    /* the new keys win: convert only when neither was present */
    {
        FgPick p = fg_resolve(false, 0, false, 0, 5, 1, 0);
        CHECK(p.method == FGM_FSR3 && p.mult == 5);
        p = fg_resolve(true, FGM_DLSS, true, 3, 5, 1, 0);
        CHECK(p.method == FGM_DLSS && p.mult == 3);
        /* only the method key: no conversion, multiplier Auto */
        p = fg_resolve(true, FGM_TRIFORCE, false, 0, 7, 1, 2);
        CHECK(p.method == FGM_TRIFORCE && p.mult == FGX_AUTO);
        /* only the multiplier key: method Off */
        p = fg_resolve(false, 0, true, 6, 7, 1, 2);
        CHECK(p.method == FGM_OFF && p.mult == 6);
        /* out-of-range new values are clamped */
        p = fg_resolve(true, 9, true, 99, 0, 0, 0);
        CHECK(p.method == FGM_DLSS && p.mult == FGX_MAX);
        p = fg_resolve(true, -2, true, 0, 0, 0, 0);
        CHECK(p.method == FGM_OFF && p.mult == FGX_AUTO);
    }

    /* the run-time values: framegen, by and dlssg as the renderer reads them today */
    for (int x = FGX_AUTO; x <= FGX_MAX; x++) {
        Run t = runtime(FGM_TRIFORCE, x), f = runtime(FGM_FSR3, x);
        CHECK(t.framegen == x && t.by == 0 && t.dlssg == 0);
        CHECK(f.framegen == x && f.by == 1 && f.dlssg == 0);
    }
    CHECK(runtime(FGM_OFF, 6).framegen == 0 && runtime(FGM_OFF, 6).dlssg == 0 && runtime(FGM_OFF, 6).by == 0);
    CHECK(runtime(FGM_FSR4, 6).framegen == 9 && runtime(FGM_FSR4, 6).dlssg == 0 && runtime(FGM_FSR4, 6).by == 0);
    CHECK(runtime(FGM_DLSS, 2).dlssg == 1 && runtime(FGM_DLSS, 3).dlssg == 2 && runtime(FGM_DLSS, 4).dlssg == 3);
    CHECK(runtime(FGM_DLSS, 3).framegen == 0 && runtime(FGM_DLSS, 3).by == 0);
    CHECK(runtime(FGM_DLSS, FGX_AUTO).dlssg == 1 && runtime(FGM_DLSS, 8).dlssg == 3);

    /* round trip: every old value, old -> new -> run-time, means what it did */
    for (int by = -1; by <= 1; by++)
        for (int dlssg = 0; dlssg <= 3; dlssg++)
            for (int fg = 0; fg <= 9; fg++) {
                const Method m = conv_m(fg, by, dlssg);
                const Run r = runtime(m, conv_x(fg, by, dlssg));
                if (dlssg >= 1) {
                    CHECK(r.dlssg == dlssg && r.framegen == 0);
                } else {
                    CHECK(r.dlssg == 0 && r.framegen == fg);
                    if (fg >= 1 && fg <= 8) CHECK(r.by == (by == 1 ? 1 : 0));
                }
            }

    /* the clamp for what shows and runs under a method: DLSS 2x to 4x (or the card's), Auto 2x; the others as saved. It is never saved */
    for (int x = FGX_AUTO; x <= FGX_MAX; x++) {
        for (Method m : {FGM_TRIFORCE, FGM_FSR3}) CHECK(fg_mult_under(m, x) == x);
        for (Method m : {FGM_OFF, FGM_FSR4}) CHECK(fg_mult_under(m, x) == x);
        const int want = x == FGX_AUTO ? 2 : x > 4 ? 4 : x;
        CHECK(fg_mult_under(FGM_DLSS, x) == want);
        for (int hi = 2; hi <= 4; hi++) {
            const int w = x == FGX_AUTO ? 2 : x > hi ? hi : x;
            CHECK(fg_mult_under(FGM_DLSS, x, hi) == w);
        }
    }
    /* Triforce 6x -> FSR 4 -> Triforce = 6x; Triforce 6x -> DLSS = 4x; Off -> DLSS from Auto = 2x */
    {
        int x = 6;
        x = fg_mult_under(FGM_FSR4, x);
        x = fg_mult_under(FGM_TRIFORCE, x);
        CHECK(x == 6);
        CHECK(fg_mult_under(FGM_DLSS, 6) == 4);
        int a = fg_mult_under(FGM_OFF, FGX_AUTO);
        CHECK(fg_mult_under(FGM_DLSS, a) == 2);
    }

    /* what shows: a saved FSR 4 not offered is Triforce 2x; DLSS above the card's most shows the most; Auto with DLSS is 2x */
    {
        FgPick s = fg_shown(FGM_FSR4, 6, false);
        CHECK(s.method == FGM_TRIFORCE && s.mult == 2);
        s = fg_shown(FGM_FSR4, 6, true);
        CHECK(s.method == FGM_FSR4 && s.mult == 6);
        s = fg_shown(FGM_DLSS, 4, true, 2);
        CHECK(s.method == FGM_DLSS && s.mult == 2);
        s = fg_shown(FGM_DLSS, 8, true);
        CHECK(s.mult == 4);
        s = fg_shown(FGM_DLSS, FGX_AUTO, true);
        CHECK(s.mult == 2);
        s = fg_shown(FGM_TRIFORCE, 7, false);
        CHECK(s.method == FGM_TRIFORCE && s.mult == 7);
        s = fg_shown(FGM_OFF, 5, true);
        CHECK(s.method == FGM_OFF && s.mult == 5);
    }

    /* the restart rule on run values (the DLSS state that runs): a saved Auto and a saved 2x are one state, a saved 6x and a saved 4x
       one state; only DLSS 2x to 3x differs, and only on Windows */
    for (bool win : {false, true}) {
        const int a = fg_restart_value(win, FGM_DLSS, FGX_AUTO), x2 = fg_restart_value(win, FGM_DLSS, 2);
        const int x4 = fg_restart_value(win, FGM_DLSS, 4), x6 = fg_restart_value(win, FGM_DLSS, 6), x3 = fg_restart_value(win, FGM_DLSS, 3);
        CHECK(a == x2 && x4 == x6);
        CHECK((x2 != x3) == win);
        CHECK(fg_restart_value(win, FGM_TRIFORCE, 3) == fg_restart_value(win, FGM_TRIFORCE, 6));
    }
    /* the rows named: switching DLSS on or off names the method row alone; changing only DLSS's multiplier names the multiplier row
       alone; the decision (some row differs) is the combined value's */
    for (bool win : {false, true})
        for (int m0 = FGM_OFF; m0 <= FGM_DLSS; m0++)
            for (int x0 = FGX_AUTO; x0 <= FGX_MAX; x0++)
                for (int m1 = FGM_OFF; m1 <= FGM_DLSS; m1++)
                    for (int x1 = FGX_AUTO; x1 <= FGX_MAX; x1++) {
                        const int s0 = fg_restart_value(win, (Method)m0, x0), s1 = fg_restart_value(win, (Method)m1, x1);
                        const int hm = fg_restart_row_value(win, false, (Method)m1, x1, true, s0) != s0;
                        const int hx = fg_restart_row_value(win, true, (Method)m1, x1, true, s0) != s0;
                        CHECK((hm || hx) == (s0 != s1));
                        CHECK(hm == (win && (m0 == FGM_DLSS) != (m1 == FGM_DLSS)));
                        CHECK(hx == (win && m0 == FGM_DLSS && m1 == FGM_DLSS && s0 != s1));
                        CHECK(fg_restart_row_value(win, false, (Method)m1, x1, false, 0) == s1);
                        CHECK(fg_restart_row_value(win, true, (Method)m1, x1, false, 0) == s1);
                    }

    /* the guard bites: a conversion that ignored dlssg would fail the grid above */
    CHECK(conv_m(5, 0, 2) != FGM_TRIFORCE);
    std::puts("PASS: frame generation method and multiplier: conversion, new keys win, run-time values, clamp, what shows");
    return 0;
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="framegen-method-") as tmp:
        tmp = Path(tmp)
        src, exe = tmp / "method.cpp", tmp / "method.exe"
        src.write_text(FIXTURE.replace("@ROOT@", ROOT.as_posix()), encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
