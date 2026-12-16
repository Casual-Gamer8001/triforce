/* (Triforce) ESS Turning (the Gameplay tab's row, with R Stick Mode C Buttons): as the N64's, a push of the left stick too small
   to walk turns Link in place, by ESS_STEP_DEG a step, one every ESS_STEP_NS (0.05 s) whatever the frame rate (a straight set each, no
   easing: it steps as the N64's did), toward the way the stick points from the camera's view, stopping once he faces it. While
   the follow camera turns behind him (host/oot_camera_follow.c) the way he is turned to turns with it, so a held push keeps him
   turning; while it waits after Z, he turns till he faces the stick's way. Not while ZL is held, an item is aimed, first person
   or the game's events have him.

   The pad's side (host/nn_hid.c, after the Shield row's): a push in the ESS band is kept from the game (he does not walk) and
   noted; the turning is the player camera's update's (host/mouse_native.c, the game's thread, once a frame), which takes the
   steps the time since the last gives. */
#include "hos.h"
#include "oot_game.h"
#include "oot_first_person.h"
#include "../gpu/vk/vk_api.h"
#include <math.h>
#include <stdint.h>
#include <string.h>

#define ESS_STEP_DEG 9.89
#define ESS_STEP_NS 50000000LL   /* (0.05 s a step) */
#define ESS_LOW 0.12             /* (the stick's push, 0..1: below, nothing; up to ESS_HIGH, ESS; above, walking) */
#define ESS_HIGH 0.35
#define CAMERAS_SLOT 0x84ca6bc0ULL
#define VIEW_VTABLE 0x84c18a88ULL

int rx_option(int id, int otherwise);
int hos_ini_option(const char *key, int otherwise);
int hos_rstick_c(void);
int hos_shield_zl_held(void);
int oot_game_free_play(void);

static volatile int g_on;           /* (a push in the band at the last read) */
static volatile float g_push[2];    /* (its x right, y up, -1..1) */

static int ess_enabled(void) {
    static int file = -1;
    if (file < 0) file = hos_ini_option("ess_turn", 1);
    return hos_rstick_c() && rx_option(HOS_OPT_ESS_TURN, file) == 1;
}

/* the pad's read: stick[0], stick[1] the left stick */
void hos_oot_ess_pad(uint64_t buttons, int32_t stick[4]) {
    (void)buttons;
    g_on = 0;
    if (!ess_enabled() || hos_shield_zl_held() || oot_aim_mode()) return;
    const double x = stick[0] / 32767.0, y = stick[1] / 32767.0, m = sqrt(x * x + y * y);
    if (m < ESS_LOW || m > ESS_HIGH) return;
    g_push[0] = (float)x, g_push[1] = (float)y, g_on = 1;
    stick[0] = stick[1] = 0;   /* (he turns, he does not walk) */
}

static double wrap(double d) {
    d = fmod(d + 180.0, 360.0);
    return (d < 0 ? d + 360.0 : d) - 180.0;
}
static int view_yaw(double *yaw) {   /* (the camera's way: 0 toward +z, 90 toward +x; host/oot_camera_follow.c's) */
    const uint64_t manager = oot_game_ptr(oot_game_ptr(CAMERAS_SLOT));
    uint32_t n = 0;
    const uint64_t cameras = manager && oot_game_rd(manager + 32, &n, 4) && n ? oot_game_ptr(manager + 40) : 0;
    const uint64_t camera = cameras ? oot_game_ptr(cameras) : 0, view = camera ? oot_game_ptr(camera + 120) : 0;
    double eye[3], at[3];
    if (!view || oot_game_ptr(view) != VIEW_VTABLE || !oot_game_rd(view + 96, eye, sizeof eye) || !oot_game_rd(view + 120, at, sizeof at))
        return 0;
    const double x = at[0] - eye[0], z = at[2] - eye[2];
    if (!(x * x + z * z > 1e-9) || !isfinite(x) || !isfinite(z)) return 0;
    *yaw = atan2(x, z) * 57.29577951308232;
    return 1;
}

/* the player camera's update: the steps due */
void hos_oot_ess_frame(void) {
    static int64_t next;
    const int64_t now = hos_now_ns();
    double a, b;
    unsigned begun;
    if (!g_on || !oot_game_free_play() || oot_fp_yaw(&a, &b, &begun)) {
        next = 0;
        return;
    }
    if (next && now < next) return;
    int steps = next ? (int)((now - next) / ESS_STEP_NS) + 1 : 1;
    if (steps > 4) steps = 4;   /* (a long frame: not a sudden spin) */
    next = (next ? next : now) + (int64_t)steps * ESS_STEP_NS;
    if (next < now) next = now + ESS_STEP_NS;
    const uint64_t actor = oot_link_actor();
    float r[9];
    double view;
    if (!actor || !oot_game_rd(actor + 0x328, r, sizeof r) || !isfinite(r[2]) || !isfinite(r[8]) || !view_yaw(&view)) return;
    /* (the stick's way in the world: up is the view's way, right turns it as the view's right does: the angle falls) */
    const double want = wrap(view - atan2(g_push[0], g_push[1]) * 57.29577951308232);
    double yaw = atan2(r[2], r[8]) * 57.29577951308232;
    for (int i = 0; i < steps; i++) {
        const double gap = wrap(want - yaw);
        if (fabs(gap) < ESS_STEP_DEG * 0.5) break;
        yaw = wrap(yaw + (gap > 0 ? ESS_STEP_DEG : -ESS_STEP_DEG));
    }
    oot_hold_link_yaw(actor, yaw / 57.29577951308232);
}
