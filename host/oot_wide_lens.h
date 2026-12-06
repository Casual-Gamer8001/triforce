/* ((Triforce, 12-05) A picture of another shape than 16:9 adds to the game's 16:9 view and never crops it.)

   The game was made for a 16:9 picture: its cameras' own ratio is 16:9 (a camera's +0x140) and their angle is the vertical one
   (+0x13c). nx2/oot_wide.py gives every 16:9 camera the picture's ratio (hos_wide_ratio) at the game's angle, so a picture wider
   than 16:9 keeps the 16:9 view's height and shows more at its sides; a narrower one (16:10 such as the Steam Deck's 1280x800,
   4:3) kept the height too and cut off the 16:9 view's sides. On a narrower picture the angle is opened here so that the 16:9
   view's width is kept and the picture shows more above and below it:

       tan(angle' / 2) = tan(angle / 2) x (16:9 / ratio)

   16:9 and wider pictures keep the game's angle, bit for bit. host/oot_fov.c applies it at the camera update's lens site, for
   every camera whose own ratio is 16:9 (play, conversations, cutscenes; a portrait's other ratio keeps its angle), after the
   Field of view row: the row says what the 16:9 view shows, so a value means the same on every screen. The site is before the
   game writes the angle and its half angle's sine, cosine and tangent into the projection, so the game's culling is made from
   the same opened view it draws. The camera's own angle is not written, only the register the projection is made from, so
   what reads the camera's angle keeps the game's: the camera's wall clearance (f_8073a4a0, from its own copy of the angle;
   nx2/oot_wide.py's clearance site keeps its ratio 16:9 too) is sized as on a 16:9 screen.

   Plain C, math.h only: tests/test_oot_wide_lens.py runs it without the game. */
#ifndef OOT_WIDE_LENS_H
#define OOT_WIDE_LENS_H

#include <math.h>

#define OOT_WIDE_GAME_RATIO (16.0f / 9.0f)

/* How many times the 16:9 view's height a picture of ratio (width over height) shows: 16:9 over ratio on a narrower one
   (the 16:9 view's width kept), 1 on 16:9 and on a wider one (its height kept), and 1 for no picture set (0: the game's own
   16:9) or a ratio that is not one */
static inline float oot_wide_taller(float ratio) {
    return ratio > 0.0f && ratio < OOT_WIDE_GAME_RATIO ? OOT_WIDE_GAME_RATIO / ratio : 1.0f;
}

/* Whether a camera's own ratio is 16:9 (within 0.01, as nx2/oot_wide.py's ratio site tells the cameras that take the
   picture's ratio) */
static inline int oot_wide_camera_16_9(float own) {
    const float d = own - OOT_WIDE_GAME_RATIO;
    return d <= 0.01f && d >= -0.01f;
}

/* The vertical angle (radians) a camera whose own ratio is own is drawn at on a picture of ratio, from the angle it has
   (after the Field of view row). The angle itself, bit for bit, on a picture of 16:9 or wider (or none set), for a camera of
   another ratio, and for an angle that is not one (not finite, 0 or less, half a turn or more); else opened so that the
   picture shows the 16:9 view's whole width */
static inline float oot_wide_lens_angle(float angle, float own, float ratio) {
    const float taller = oot_wide_taller(ratio);
    if (taller == 1.0f || !oot_wide_camera_16_9(own)) return angle;
    if (!isfinite(angle) || angle <= 0.0f || angle >= 3.141592654f) return angle;
    return 2.0f * atanf(tanf(angle * 0.5f) * taller);
}

#endif
