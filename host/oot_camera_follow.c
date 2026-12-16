/* (Triforce) The N64's follow camera for the R Stick Mode's C buttons (the right stick is the C buttons, so nothing turns the
   camera but the game): the view eases round to behind Link, whether he walks or stands, so a turn of his is a turn of the
   view, as the N64's. Not while ZL is held or the camera is not the one following him (a lock-on, an event's, first person),
   and for FOLLOW_WAIT_NS after: the angle Z left the view at stays a while, for the N64's ESS turns and snap angles.

   Called by the player camera's update (host/mouse_native.c hos_mouse_camera, the game's thread, once a frame). The view's
   way is the camera's own eye to its target (the camera manager's first camera's view, as host/oot_state_tap.c reads it:
   0 toward +z, 90 toward +x), Link's way his rotation's forward (+z by rows: [2], [8]); both angles fall as the view turns
   right, as the camera's yaw at +0x1a4 does, so the yaw is moved by the share of the gap that the frame's time gives. */
#include "hos.h"
#include "oot_game.h"
#include <math.h>
#include <stdint.h>
#include <string.h>

#define CAMERAS_SLOT 0x84ca6bc0ULL   /* (the camera manager's: host/hos_main.c oot_gameplay_view) */
#define VIEW_VTABLE 0x84c18a88ULL    /* (a camera's view) */
#define YAW_AT 0x1a4
#define STATE_AT 0x204
#define FOLLOW_WAIT_NS 2500000000LL   /* (after Z or another camera, the view kept where it was left) */
#define FOLLOW_RATE 1.25              /* (the share of the gap closed a second, as an easing's: e^-rate) */
#define FOLLOW_MOST 75.0              /* (degrees a second at most) */

int hos_rstick_c(void);        /* host/radial_menu_game.c */
int hos_shield_zl_held(void);  /* host/oot_shield_button.c: ZL held at the last read */
int oot_fp_yaw(double *yaw_deg, double *view0_deg, unsigned *begun);   /* host/oot_first_person.c */
int oot_game_free_play(void);  /* host/oot_game.c */

static double wrap(double d) {
    d = fmod(d + 180.0, 360.0);
    return (d < 0 ? d + 360.0 : d) - 180.0;
}
/* the view's way in degrees (0 toward +z, 90 toward +x), 0 when it cannot be read */
static int view_yaw(double *yaw) {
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

/* 1 when it turned the camera this update (the mouse camera then starts from the new angle) */
int hos_oot_camera_follow(uint64_t cam) {
    static int64_t wait_until, last_ns;
    const int64_t now = hos_now_ns();
    const double dt = last_ns && now - last_ns < 200000000LL ? (now - last_ns) / 1e9 : 0.0;
    last_ns = now;
    if (!hos_rstick_c() || !cam) return 0;
    uint32_t state = 0;
    double a, b;
    unsigned begun;
    const int following = oot_game_rd(cam + STATE_AT, &state, 4) && (state == 3 || state == 4);
    if (hos_shield_zl_held() || !following || oot_fp_yaw(&a, &b, &begun) || !oot_game_free_play()) {
        wait_until = now + FOLLOW_WAIT_NS;
        return 0;
    }
    if (now < wait_until || dt <= 0.0) return 0;
    float r[9], yaw;
    double view;
    const uint64_t actor = oot_link_actor();
    if (!actor || !oot_game_rd(actor + 0x328, r, sizeof r) || !isfinite(r[2]) || !isfinite(r[8]) || r[2] * r[2] + r[8] * r[8] < 1e-6f ||
        !view_yaw(&view) || !oot_game_rd(cam + YAW_AT, &yaw, 4) || !isfinite(yaw))
        return 0;
    const double gap = wrap(atan2(r[2], r[8]) * 57.29577951308232 - view);
    double step = gap * (1.0 - exp(-FOLLOW_RATE * dt));
    const double most = FOLLOW_MOST * dt;
    step = step > most ? most : step < -most ? -most : step;
    if (fabs(step) < 1e-4) return 0;
    yaw = (float)wrap(yaw + step);
    return oot_game_poke(cam + YAW_AT, &yaw, 4);
}
