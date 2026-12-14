/* (Triforce) The System tab's Field of view row: the camera's vertical angle in play, in percent of the game's own.

   nx2/oot_patches.py (patch_fov) calls hos_oot_fov in the camera update f_804e48c0, right after it loads the angle (the
   camera's +0x13c, into s0) and before it writes the angle and its half angle's sine, cosine and tangent into the
   projection: the picture and the game's own culling are then both made from the angle chosen.

   Only the view of the game's first camera is changed, the one Link is played through; an event's camera (a cutscene)
   keeps the angle it was written with. The camera's own angle is never written: the game's zooms still move it, every
   update starts from it again, and at 100% the call returns before it reads anything, so the angle is the game's
   (oot_play.h oot_fov_angle has the rule).

   ((Triforce, 12-05) And a picture narrower than 16:9 (16:10, 4:3) shows the whole 16:9 view and more above and below, never
   less at the sides: after the row, every camera whose own ratio is 16:9 (play, conversations, cutscenes) has its angle
   opened so the 16:9 view's width is kept (oot_wide_lens.h has the rule and why it is here). The row's angle is the 16:9
   view's, so a value means the same on every screen. On a 16:9 or wider picture at 100% the call still returns before it
   reads anything.) */
#include "hos.h"
#include "oot_play.h"
#include "oot_wide_lens.h"
#include "../gpu/vk/vk_api.h"
#include <string.h>

int rx_option(int id, int otherwise);
extern volatile float hos_wide_ratio;   /* (host/hos_main.c: the picture's ratio, 0 for the game's own 16:9) */

/* Whether camera gives the view of play outside an event: the one the Field of view row changes */
static int fov_gameplay(Ctx *c, uint64_t camera) {
    const uint64_t views = recomp_load64(c, camera + 0x18);
    const uint64_t view = views ? recomp_load64(c, views + 8) : 0;
    if (!view || recomp_load64(c, view) != 0x84c18a88ULL) return 0;   /* (sead::LookAtCamera's vtable) */

    /* (CameraMgr's first camera gives the view of play, as host/hos_main.c oot_gameplay_view finds it for the free camera:
       portraits, reflections and the interface's views are others') */
    const uint64_t singleton = recomp_load64(c, 0x84ca6bc0ULL);
    const uint64_t manager = singleton ? recomp_load64(c, singleton) : 0;
    const uint64_t cameras = manager && recomp_load32(c, manager + 32) ? recomp_load64(c, manager + 40) : 0;
    const uint64_t main_camera = cameras ? recomp_load64(c, cameras) : 0;
    if (!main_camera || recomp_load64(c, main_camera + 120) != view) return 0;

    /* (an event plays: its camera is the event's own) */
    const uint64_t event_singleton = recomp_load64(c, 0x84c9e090ULL);
    const uint64_t events = event_singleton ? recomp_load64(c, event_singleton) : 0;
    return !(events && recomp_load64(c, events + 104));
}

volatile float hos_play_fov;   /* (the gameplay camera's vertical angle as drawn, radians: host/hos_main.c hos_play_project) */
void hos_oot_fov(Ctx *c, uint64_t camera) {
    const int percent = rx_option(HOS_OPT_FOV, 100);
    if (camera && fov_gameplay(c, camera)) {
        float a;
        memcpy(&a, c->vreg[0], sizeof a);
        const float d = oot_fov_angle(a, percent), p = hos_wide_ratio;
        hos_play_fov = oot_wide_taller(p) != 1.0f ? oot_wide_lens_angle(d, (float)16 / 9, p) : d;
    }
    const int row = !(percent == 100 || percent < 50 || percent > 150);
    const float picture = hos_wide_ratio;
    /* ((Triforce, 12-05) a narrower picture: every 16:9 camera's angle is opened, whatever the row says) */
    const int taller = oot_wide_taller(picture) != 1.0f;
    if ((!row && !taller) || !camera) return;

    float angle;
    memcpy(&angle, c->vreg[0], sizeof angle);
    float drawn = row && fov_gameplay(c, camera) ? oot_fov_angle(angle, percent) : angle;
    if (taller) {   /* ((Triforce, 12-05) after the row: its angle is the 16:9 view's. The camera's own ratio, +0x140) */
        const uint32_t own_bits = (uint32_t)recomp_load32(c, camera + 0x140);
        float own;
        memcpy(&own, &own_bits, sizeof own);
        drawn = oot_wide_lens_angle(drawn, own, picture);
    }
    uint32_t was, bits;
    memcpy(&was, &angle, sizeof was);
    memcpy(&bits, &drawn, sizeof bits);
    if (bits == was) return;
    a64_vset64(c->vreg[0], bits);
}
