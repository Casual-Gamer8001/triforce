/* ((Triforce) NetPlay's Rebirth fairy against the world (host/hos_main.c oot_fairy_view; Amber, 12-13: "my fairy already works,
   just doesnt collide with walls yet"). The fairy is moved along what it meets, never nearer than OOT_FAIRY_RADIUS to it, and
   its camera brought in before a wall comes between them. What it meets is the ray's: 1 when the segment from `from` to `to`
   hits something, with the share of the segment before the hit (0 to 1) and the surface's normal (host/hos_main.c: the game's
   own ray cast; tests/test_oot_fairy_move.py: walls of its own). No ray, or one that never hits: moved as before. */
#ifndef OOT_FAIRY_MOVE_H
#define OOT_FAIRY_MOVE_H

#include <math.h>

#define OOT_FAIRY_RADIUS 0.25         /* (m: how near it comes to a wall, a floor or a ceiling) */
#define OOT_FAIRY_CAMERA_GAP 0.2      /* (m: the camera kept off a wall between it and the fairy) */
#define OOT_FAIRY_CAMERA_NEAREST 0.3  /* (m: never nearer the fairy than this) */
#define OOT_FAIRY_CAMERA_OUT 4.0      /* (m/s: back out once the wall is gone; in at once) */

typedef int (*OotFairyRay)(void *ctx, const double from[3], const double to[3], double *share, double normal[3]);

static double oot_fairy_len(const double v[3]) { return sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }

/* (a hit's normal made whole and turned against the way the ray went: a missing one is the way back) */
static void oot_fairy_facing(double n[3], const double dir[3]) {
    const double l = oot_fairy_len(n);
    if (!(l > 1e-6)) {
        for (int i = 0; i < 3; i++) n[i] = -dir[i];
        return;
    }
    for (int i = 0; i < 3; i++) n[i] /= l;
    if (n[0] * dir[0] + n[1] * dir[1] + n[2] * dir[2] > 0)
        for (int i = 0; i < 3; i++) n[i] = -n[i];
}

/* (out of anything nearer than OOT_FAIRY_RADIUS on its six sides) */
static void oot_fairy_push_out(OotFairyRay ray, void *ctx, double pos[3]) {
    static const double side[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (int s = 0; s < 6; s++) {
        const double to[3] = {pos[0] + side[s][0] * OOT_FAIRY_RADIUS, pos[1] + side[s][1] * OOT_FAIRY_RADIUS,
                              pos[2] + side[s][2] * OOT_FAIRY_RADIUS};
        double share = 1, n[3] = {0, 0, 0};
        if (!ray(ctx, pos, to, &share, n)) continue;
        const double push = OOT_FAIRY_RADIUS * (1 - fmin(1.0, fmax(0.0, share)));
        for (int i = 0; i < 3; i++) pos[i] -= side[s][i] * push;
    }
}

/* The fairy moved by `move`: as far as it goes before it is OOT_FAIRY_RADIUS from what the ray meets, the rest slid along that
   surface (up to four times, for corners), then out of anything still that near. */
static void oot_fairy_move(OotFairyRay ray, void *ctx, double pos[3], const double move[3]) {
    double m[3] = {move[0], move[1], move[2]};
    if (!(oot_fairy_len(m) > 1e-9)) return;
    for (int pass = 0; pass < 4; pass++) {
        const double len = oot_fairy_len(m);
        if (!(len > 1e-6)) break;
        const double dir[3] = {m[0] / len, m[1] / len, m[2] / len}, reach = len + OOT_FAIRY_RADIUS;
        const double to[3] = {pos[0] + dir[0] * reach, pos[1] + dir[1] * reach, pos[2] + dir[2] * reach};
        double share = 1, n[3] = {0, 0, 0};
        if (!ray(ctx, pos, to, &share, n)) {
            for (int i = 0; i < 3; i++) pos[i] += m[i];
            break;
        }
        const double go = fmin(len, fmax(0.0, fmin(1.0, fmax(0.0, share)) * reach - OOT_FAIRY_RADIUS));
        for (int i = 0; i < 3; i++) pos[i] += dir[i] * go;
        oot_fairy_facing(n, dir);
        double rest[3], into = 0;
        for (int i = 0; i < 3; i++) rest[i] = dir[i] * (len - go), into += rest[i] * n[i];
        for (int i = 0; i < 3; i++) m[i] = rest[i] - n[i] * into;   /* (the rest, less its part into the surface) */
    }
    oot_fairy_push_out(ray, ctx, pos);
}

/* How far back from the fairy (at) toward where its camera would be (eye) the camera may sit: all the way when nothing is
   between them, else OOT_FAIRY_CAMERA_GAP short of what is, never under OOT_FAIRY_CAMERA_NEAREST. */
static double oot_fairy_camera_room(OotFairyRay ray, void *ctx, const double at[3], const double eye[3]) {
    const double v[3] = {eye[0] - at[0], eye[1] - at[1], eye[2] - at[2]}, full = oot_fairy_len(v);
    double share = 1, n[3] = {0, 0, 0};
    if (!(full > 1e-6) || !ray(ctx, at, eye, &share, n)) return full;
    return fmax(fmin(OOT_FAIRY_CAMERA_NEAREST, full), fmin(full, fmin(1.0, fmax(0.0, share)) * full - OOT_FAIRY_CAMERA_GAP));
}

/* (the camera's distance now: in at once to the room it has, back out at OOT_FAIRY_CAMERA_OUT; below 0, the flight's first) */
static double oot_fairy_camera_ease(double now_d, double room, double dt) {
    return now_d < 0 || room < now_d ? room : fmin(room, now_d + OOT_FAIRY_CAMERA_OUT * dt);
}

#endif
