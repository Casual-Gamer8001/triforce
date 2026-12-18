"""NetPlay's Rebirth fairy along walls, floors and ceilings (host/oot_fairy_move.h; host/hos_main.c oot_fairy_view gives it the
game's own ray cast). The harness gives it a room of its own instead: walls 5 m out on x and z, a floor at 0 and a ceiling at
4 m, and a pillar from 1 to 2 m on x and z.

- A fairy flown at a wall, the floor or the ceiling stops OOT_FAIRY_RADIUS (0.25 m) short of it and never goes through, even
  in a step longer than the gap (14 m/s over a slow frame).
- Flown at a slant, it slides along the wall; into a corner, it stops at both; at the pillar, short of its face.
- One already nearer than that (a slant's stop) is pushed back out; with nothing to meet, it moves as it did before.
- The camera: all of its 3 m with nothing between, else 0.2 m short of the wall, never under 0.3 m; in at once, out at 4 m/s.
- oot_fairy_view moves the fairy and its camera through them.
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "gcc"]

ROOT = Path(__file__).resolve().parents[1]
HOST = ROOT / "host"

failures = []


def check(ok, what):
    if not ok:
        failures.append(what)
        print("FAIL:", what)


HARNESS = r'''
#include "oot_fairy_move.h"
#include <stdio.h>
static int failures;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); failures++; } } while (0)
#define NEAR(a, b) (fabs((a) - (b)) < 0.002)

/* (the room: quads on one axis at one value, within lo..hi on the other two; the pillar's four sides) */
typedef struct { int axis; double at, lo[3], hi[3]; } Quad;
static const Quad room[] = {
    {0, 5, {0, 0, -5}, {0, 4, 5}}, {0, -5, {0, 0, -5}, {0, 4, 5}}, {2, 5, {-5, 0, 0}, {5, 4, 0}}, {2, -5, {-5, 0, 0}, {5, 4, 0}},
    {1, 0, {-5, 0, -5}, {5, 0, 5}}, {1, 4, {-5, 0, -5}, {5, 0, 5}},
    {0, 1, {0, 0, 1}, {0, 4, 2}}, {0, 2, {0, 0, 1}, {0, 4, 2}}, {2, 1, {1, 0, 0}, {2, 4, 0}}, {2, 2, {1, 0, 0}, {2, 4, 0}},
};
static int rays, empty_world;
static int ray(void *ctx, const double from[3], const double to[3], double *share, double normal[3]) {
    (void)ctx;
    rays++;
    if (empty_world) return 0;
    double best = 2;
    int which = -1;
    for (int q = 0; q < (int)(sizeof room / sizeof room[0]); q++) {
        const int a = room[q].axis;
        const double d = to[a] - from[a];
        if (fabs(d) < 1e-12) continue;
        const double t = (room[q].at - from[a]) / d;
        if (t < 0 || t > 1 || t >= best) continue;
        int inside = 1;
        for (int k = 0; k < 3; k++) {
            if (k == a) continue;
            const double p = from[k] + (to[k] - from[k]) * t;
            if (p < room[q].lo[k] - 1e-9 || p > room[q].hi[k] + 1e-9) inside = 0;
        }
        if (inside) best = t, which = q;
    }
    if (which < 0) return 0;
    *share = best;
    normal[0] = normal[1] = normal[2] = 0, normal[room[which].axis] = 1;   /* (either side: the move turns it) */
    return 1;
}
static void fly(double p[3], double dx, double dy, double dz, int steps, double *max_x) {
    for (int i = 0; i < steps; i++) {
        const double m[3] = {dx, dy, dz};
        oot_fairy_move(ray, NULL, p, m);
        if (max_x && p[0] > *max_x) *max_x = p[0];
    }
}
int main(void) {
    {   /* (at the +x wall at 3 m/s, 60 a second: stops 0.25 m short, never past it) */
        double p[3] = {0, 2, -3}, top = -9;
        fly(p, 0.05, 0, 0, 200, &top);
        CHECK(NEAR(p[0], 4.75) && top <= 4.75 + 1e-6 && NEAR(p[1], 2) && NEAR(p[2], -3));
    }
    {   /* (at a slant: along the wall, as far as the move along it goes) */
        double p[3] = {0, 2, -3}, top = -9;
        fly(p, 0.05, 0, 0.02, 200, &top);
        CHECK(NEAR(p[0], 4.75) && top <= 4.75 + 1e-6 && NEAR(p[2], 1.0));
    }
    {   /* (down to the floor, up to the ceiling) */
        double p[3] = {-3, 2, -3};
        fly(p, 0, -0.05, 0, 100, NULL);
        CHECK(NEAR(p[1], 0.25));
        fly(p, 0, 0.05, 0, 100, NULL);
        CHECK(NEAR(p[1], 3.75));
    }
    {   /* (into a corner: both walls) */
        double p[3] = {3, 2, 3};
        fly(p, 0.05, 0, 0.05, 100, NULL);
        CHECK(NEAR(p[0], 4.75) && NEAR(p[2], 4.75));
    }
    {   /* (one long step, 1.4 m, from 1 m and from 0.4 m out: not through) */
        double p[3] = {4.0, 2, -3}, q[3] = {4.6, 2, -3};
        fly(p, 1.4, 0, 0, 1, NULL);
        fly(q, 1.4, 0, 0, 1, NULL);
        CHECK(NEAR(p[0], 4.75) && q[0] <= 4.75 + 1e-6 && q[0] > 4.7);
    }
    {   /* (the pillar's face, from outside) */
        double p[3] = {-2, 2, 1.5};
        fly(p, 0.05, 0, 0, 100, NULL);
        CHECK(NEAR(p[0], 0.75) && NEAR(p[2], 1.5));
    }
    {   /* (nearer than 0.25 m already: out again on any move) */
        double p[3] = {4.9, 2, -3};
        fly(p, 0, 0.001, 0, 1, NULL);
        CHECK(NEAR(p[0], 4.75));
    }
    {   /* (nothing to meet: as before) */
        double p[3] = {1, 2, 3};
        empty_world = 1;
        fly(p, 0.3, -0.2, 0.1, 10, NULL);
        empty_world = 0;
        CHECK(NEAR(p[0], 4) && NEAR(p[1], 0) && NEAR(p[2], 4));
    }
    {   /* (the camera: clear, past a wall, against one; in at once, out at 4 m/s) */
        const double at[3] = {0, 2, -3}, eye[3] = {-3, 2, -3}, behind[3] = {-6, 2, -3};
        const double at2[3] = {-4.9, 2, -3}, eye2[3] = {-7.9, 2, -3};
        CHECK(NEAR(oot_fairy_camera_room(ray, NULL, at, eye), 3.0));
        CHECK(NEAR(oot_fairy_camera_room(ray, NULL, at, behind), 4.8));
        CHECK(NEAR(oot_fairy_camera_room(ray, NULL, at2, eye2), 0.3));
        CHECK(NEAR(oot_fairy_camera_ease(-1, 3.0, 0), 3.0) && NEAR(oot_fairy_camera_ease(3.0, 1.2, 0.016), 1.2));
        CHECK(NEAR(oot_fairy_camera_ease(1.2, 3.0, 0.1), 1.6) && NEAR(oot_fairy_camera_ease(2.9, 3.0, 0.1), 3.0));
    }
    printf("FAIRY %d (%d rays)\n", failures, rays);
    return failures ? 1 : 0;
}
'''


def build_and_run(cc, tmp):
    shutil.copy(HOST / "oot_fairy_move.h", tmp / "oot_fairy_move.h")
    (tmp / "harness.c").write_text(HARNESS, encoding="utf-8")
    exe = tmp / ("harness.exe" if os.name == "nt" else "harness")
    cmd = cc.split() + ["-std=gnu11", "-O1", "-Wall", "-Wextra", "-Werror", "-I", str(tmp), str(tmp / "harness.c"), "-o", str(exe), "-lm"]
    built = subprocess.run(cmd, capture_output=True, text=True)
    if built.returncode:
        print(built.stdout, built.stderr)
        check(False, "the harness does not build")
        return
    ran = subprocess.run([str(exe)], capture_output=True, text=True)
    print(ran.stdout.strip())
    check(ran.returncode == 0 and "FAIRY 0" in ran.stdout, "the fairy against the room")


def sources():
    main = (HOST / "hos_main.c").read_text(encoding="utf-8", errors="replace")
    view = main[main.index("static int oot_fairy_view(") :]
    view = view[: view.index("\nvoid hos_oot_free_view(")]
    check('#include "oot_fairy_move.h"' in main, "hos_main.c includes host/oot_fairy_move.h")
    check("oot_fairy_move(fairy_ray, c, pos, move);" in view and "pos[0] += speed" not in view,
          "oot_fairy_view moves the fairy through oot_fairy_move with the game's ray")
    check("oot_fairy_camera_room(fairy_ray, c, pos, eye_still)" in view, "oot_fairy_view brings its camera in before a wall")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cc", default="gcc")
    a = ap.parse_args()
    sources()
    tmp = Path(tempfile.mkdtemp(prefix="oot_fairy_"))
    try:
        build_and_run(a.cc, tmp)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    if failures:
        print("%d FAILED" % len(failures))
        return 1
    print("PASS: the Rebirth fairy stops short of walls, floors, ceilings and a pillar, slides along them, never tunnels, is pushed "
          "back out, moves as before with nothing to meet, and its camera comes in before a wall")
    return 0


if __name__ == "__main__":
    sys.exit(main())
