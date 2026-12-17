/* (hookshot) Native mouse look (the Insert menu's "Mouse camera", off by default; HOS_MOUSE_NATIVE=1 or 0 overrides it):
   the captured mouse turns the player camera's own yaw and pitch, in degrees, with no dead zone, no response curve, no
   smoothing and no top speed, in place of the mouse as the right stick (nn_hid.c's mouse_stick).

   Where the angles are: the player camera's update, f_80644c80 (a virtual method, the camera in x0), calls
   hos_mouse_camera first (nx2/oot_patches.py, patch_mouse_camera), on the game's thread, once a frame while that camera
   runs. The camera holds its pitch limits at +0x178 ({-85, 89} in the field), its pitch at +0x18c and its yaw at +0x1a4.
   The game turns them by the right stick in f_80649c10 (yaw, wrapped at 180) and f_8064b770 (pitch, within the limits),
   which f_80644c80 calls only while the stick is out of its dead zone (found with hardware write watchpoints on the two
   angles in Kokiri Forest). Yaw falls as the view turns right and pitch rises as it tilts down.

   The camera's state at +0x204 is 3 while it follows Link by itself, and then it eases the pitch back toward its rest and,
   as Link walks, turns the yaw back behind him; the right stick makes it 4 (the player's), where the angles stay. The
   mouse does not move the stick, so the game's follow kept easing the view back toward Link's: after a while of playing,
   the camera drifted to where Link faced. So the angles the mouse chose are the host's own (target_yaw and target_pitch
   below), put back into the camera every frame: the camera's update still runs inside the frame -- its easing, its
   follow, its collision -- but what it does to the angles never adds up over the frames. The game's own right stick is
   let through: while the camera's keys or a pad turn it (nn_hid.c, hos_mouse_native_stick), its angles become the mouse's
   new start.

   The motion is added before the camera reads its input, so the game's own collision, lock-on and scripted cameras still
   follow. The camera is the mouse's only while the game gives it free control: the hook ran within the last 150 ms, the
   camera's state at +0x204 is 3 or 4, and the game holds none of the buttons that take the right stick for its own use
   (ZR, the bow's aim; L, the item wheel; R — nn_hid.c says which with hos_mouse_native_free). Otherwise (a menu, an item
   wheel, a lock-on, the bow's aim, the pause menu, cutscenes with another camera, a build the patch did not find its
   place in) the motion is the right stick as before, so the game's own menus, selections and aiming still take it.

   The sensitivity is the mouse's (the menu's Mouse sensitivity, - and =): 0.1 degrees a count at 1. HOS_MOUSE_INVERT_Y=1
   or the menu's Invert mouse vertical flips up and down. */
#include "hos.h"
#include "../gpu/vk/vk_api.h"   /* (HOS_OPT_CAMERA_CENTERING) */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "input_movie.h"   /* ((Triforce) MovieCam: an input recording's camera lines, host/input_movie.c) */

int hos_mouse_take(int32_t *dx, int32_t *dy);                                   /* display.c */
void hos_mouse_give_back(int32_t dx, int32_t dy);                               /* display.c */
int rx_option(int id, int otherwise);
extern double hos_mouse_sens;
int hos_script_mouse_take(int32_t *dx, int32_t *dy);                            /* nn_hid.c: a test script's MX=, MY= */
double hos_mouse_sensitivity(void);                                             /* nn_hid.c: the sensitivity before a read set it */
int hos_input_movie_active(void);                                               /* input_movie.c */
int hos_input_last(void);                                                       /* nn_hid.c: 1 keys or mouse, 2 a controller */
void hos_input_mouse_used(void);                                                /* nn_hid.c: the mouse turned the camera */
int64_t hos_oot_player_seen_ns(void);                                           /* hos_main.c: when Link's update last ran, 0 never */
int hos_input_movie_cam_begin(MovieCam *c, uint32_t *block, uint32_t *inputs);
void hos_input_movie_cam_end(const MovieCam *c);

enum { LIMITS_AT = 0x178, PITCH_AT = 0x18c, YAW_AT = 0x1a4, STATE_AT = 0x204 };
#define LIVE_NS 150000000LL   /* (the hook ran this recently: the camera takes the mouse) */
#define DEG_PER_COUNT 0.1
/* (the camera's state at +0x204: 3 while it follows Link by itself, where the right stick takes it over, 4 the player's) */
#define STATE_FOLLOWS 3
#define STATE_PLAYER 4
/* ((Triforce, 12-04) after a map's load, the camera's updates in which the game's angles are still the mouse's start (the
   new map's camera is put behind Link over its first frames), and how long Link's update may be away before it counts as a
   load (a map loading, a cutscene, a menu: Link is not updated) */
#define SETTLE_UPDATES 30
#define LINK_AWAY_NS 80000000LL

static volatile LONG64 last_hook_ns;
static volatile LONG64 last_camera;
static volatile LONG last_state = -1;   /* (the last camera's state at +0x204) */
static volatile LONG game_free = 1;     /* (nn_hid.c: the game leaves the camera to the player this frame) */
static volatile LONG stick_held;        /* (nn_hid.c: the camera's keys or a pad turn the camera this frame) */
static uint64_t own_camera;             /* (the camera target_yaw and target_pitch belong to) */
static float target_yaw, target_pitch;  /* (the mouse's angles: the game's own follow is undone every frame) */
static int target_ok;
static int settle;                      /* (updates left in which the game's angles are the mouse's start: settling) */
static long long applied, cameras_seen;

static float getf(uint64_t a) { float f; memcpy(&f, GP(a), 4); return f; }
static void putf(uint64_t a, float f) { memcpy(GP(a), &f, 4); }
static int32_t geti(uint64_t a) { int32_t v; memcpy(&v, GP(a), 4); return v; }

/* the menu's Mouse camera (option 6), or HOS_MOUSE_NATIVE */
static int native_on(void) {
    static const char *env;
    static int looked;
    if (!looked) looked = 1, env = getenv("HOS_MOUSE_NATIVE");
    return env ? atoi(env) != 0 : rx_option(6, 0) == 1;   /* ((Triforce) 2: Off) */
}

static int invert_y(void) {
    static int env = -1;
    if (env < 0) env = getenv("HOS_MOUSE_INVERT_Y") != NULL;
    return env || rx_option(8, 0);   /* (the menu's Invert mouse vertical) */
}
/* ((Triforce) 11-24) HOS_MOUSE_INVERT_X=1, or the menu's Invert mouse horizontal (option 190, HOS_OPT_MOUSE_INVERT_X):
   left and right. The game's own camera inversion and the menu's Invert camera X turn the right stick around, which the
   mouse is not here */
static int invert_x(void) {
    static int env = -1;
    if (env < 0) { const char *e = getenv("HOS_MOUSE_INVERT_X"); env = e && atoi(e) != 0; }
    return env || rx_option(190, 0);
}

/* a camera's angles as the game keeps them: limits in order within +-90, angles finite */
static int looks_like_camera(uint64_t cam) {
    const float lo = getf(cam + LIMITS_AT), hi = getf(cam + LIMITS_AT + 4), p = getf(cam + PITCH_AT), y = getf(cam + YAW_AT);
    return isfinite(lo) && isfinite(hi) && lo < hi && lo >= -90.0f && hi <= 90.0f && isfinite(p) && isfinite(y) &&
           fabsf(y) <= 360.0f;
}

/* Whether the game gives the camera to the player now: its update ran within the last 150 ms, its state is one the
   right stick turns (3 or 4), and none of the buttons the game takes the stick for is held. Otherwise the mouse is the
   right stick, as in As the stick: in a menu, an item wheel, a lock-on, a scripted camera or the bow's aim. */
static int free_look(void) {
    if (hos_now_ns() - InterlockedCompareExchange64(&last_hook_ns, 0, 0) >= LIVE_NS) return 0;
    const int state = last_state;
    return (state == STATE_FOLLOWS || state == STATE_PLAYER) && game_free != 0;
}

/* (Triforce) The Controls tab's Camera centering row (HOS_OPT_CAMERA_CENTERING: 1 the game's own), whatever the mouse's
   mode. The game's state-3 yaw follow asks before it runs (nx2/oot_patches.py patch_camera_centering): 0 lets it run as
   the game has it, which is the answer at the row's default and without a renderer; 1 with the row Off. (The lifted game
   calls it: the link fails without it) */
int hos_disable_camera_centering(void) { return !rx_option(HOS_OPT_CAMERA_CENTERING, 1); }

/* nn_hid.c, with each read of the controller: 1 while the game leaves the camera to the player, 0 while it takes the
   right stick for its own use (ZR, the bow's aim; L, the item wheel; R) */
void hos_mouse_native_free(int free) { InterlockedExchange(&game_free, free ? 1 : 0); }

/* nn_hid.c, with each read of the controller: 1 while the player's own right stick (the camera's keys, a pad) turns the
   camera this frame. The game has then moved the angles itself, so they are the mouse's new start: the stick and the
   mouse both turn the camera instead of undoing each other. */
void hos_mouse_native_stick(int held) { InterlockedExchange(&stick_held, held ? 1 : 0); }

/* f_80644c80's first line (nx2/oot_patches.py): cam is the player camera, the game's thread.
   (Triforce) An input recording takes each update's decisions down (HOS_INPUT_RECORD: whether the mouse camera was on,
   whether the game left the camera free, whether a stick turned it, and the degrees the mouse turned it by), and a replay
   gives them back at the same update (HOS_INPUT_PLAY) in place of the mouse, the menu's row and the window's clock: the
   camera then turns as it did, whatever the mouse and the settings do now (host/input_movie.c) */
/* ((Triforce, 11-27) The player camera's state as it changes, the first 12 times a run, with what last pushed the right
   stick (host/nn_hid.c): 3 follows Link, 4 the player's (the game's own centering waits for R3 or a recenter). A load of
   his save in the lab: -1 -> 4 -> 0 -> 3 within 0.5 s, nothing on the stick. A report: at some loads the camera stopped
   following Link until R3 (a Pro controller connected over Bluetooth while it loaded); the next log says whether the
   camera stayed in 4 and whether a stick, the mouse or the keys pushed it then. Whatever the Mouse camera row */
static void camera_state_note(uint64_t cam) {
    static uint32_t was = 0xffffffffu;
    static int said;
    static int64_t first_ns;
    static SRWLOCK lock = SRWLOCK_INIT;   /* (the game's executors update it on several threads) */
    if (said >= 12 || !looks_like_camera(cam)) return;
    uint32_t state;
    memcpy(&state, GP(cam + STATE_AT), 4);
    if (state == was) return;
    AcquireSRWLockExclusive(&lock);
    const uint32_t before = was;
    was = state;
    ReleaseSRWLockExclusive(&lock);
    if (before == state) return;
    const int64_t now = hos_now_ns();
    if (!first_ns) first_ns = now;
    said++;
    void hos_hid_rstick_said(char *out, size_t n);
    char who[320];
    hos_hid_rstick_said(who, sizeof who);
    hos_log("camera: state %d -> %u (%s), %.1f s after the first camera; the right stick last pushed by: %s",
            before == 0xffffffffu ? -1 : (int)before, state,
            state == STATE_PLAYER ? "the player's: the game follows Link again after R3" : state == STATE_FOLLOWS ? "follows Link" :
            "another view",
            (now - first_ns) / 1e9, who);
}

/* ((Triforce, 12-04) #bug-tracker "Camera centering not working sometimes when I first load up the game" (Switch Pro controller,
   two players, a child among them): the game's camera follows Link only until the right stick turns it (its state 3 -> 4, the
   player's), then stays where it was put until R3 or ZL, wherever Link goes. The Controls tab's Camera follows again row
   (HOS_OPT_CAMERA_FOLLOW: 0 the game's own, 1..4 after 1, 2, 3 or 5 s) puts the camera back in its follow state once the right
   stick (or the camera's keys, or the mouse as the stick) has been let go that long, as if R3 had been pressed but without
   its snap: the game's own follow turns it behind Link from where it is. HOS_CAMERA_FOLLOW_MS=<ms> over the row (0 off) */
static long long follow_after_ms(void) {
    static int env_read;
    static long long env_ms = -1;
    if (!env_read) {
        env_read = 1;
        const char *e = getenv("HOS_CAMERA_FOLLOW_MS");
        if (e && *e) env_ms = atoll(e);
    }
    if (env_ms >= 0) return env_ms;
    static const int ms[] = {0, 1000, 2000, 3000, 5000};
    const int row = rx_option(HOS_OPT_CAMERA_FOLLOW, 0);
    return row > 0 && row < 5 ? ms[row] : 0;
}
static void camera_follow_again(uint64_t cam) {
    static int64_t let_go_ns;
    static long long told;
    const int64_t now = hos_now_ns();
    if (stick_held) {
        let_go_ns = now;
        return;
    }
    const long long after = follow_after_ms();
    if (after <= 0 || !let_go_ns || now - let_go_ns < after * 1000000LL) return;
    uint32_t state;
    memcpy(&state, GP(cam + STATE_AT), 4);
    if (state != STATE_PLAYER) return;
    state = STATE_FOLLOWS;
    memcpy(GP(cam + STATE_AT), &state, 4);
    let_go_ns = 0;   /* (once a let-go: the next turn of the stick starts it again) */
    if (told++ < 4) hos_log("camera: follows Link again, %lld ms after the right stick was let go (Camera follows again)", after);
}

/* ((Triforce, 12-04) #bug-tracker "Game camera turning briefly to the side after dialog/transition") Whether the game's angles
   are the mouse's start at this update because a map loaded: the player camera is the same object across a load and keeps
   its yaw in the map's own frame, so the angles held in the map left, put back over the new map's camera (which the game puts
   behind Link), point another way there: a swing of 45 to 90 degrees after the load. While Link's update is away (a map
   loads, a cutscene plays) and for SETTLE_UPDATES after he is back, the game's angles are taken; the mouse still turns them */
static int settling(void) {
    const int64_t seen = hos_oot_player_seen_ns();
    if (seen && hos_now_ns() - seen > LINK_AWAY_NS) {
        settle = SETTLE_UPDATES;
        return 1;
    }
    if (settle > 0) {
        settle--;
        return 1;
    }
    return 0;
}

int (*hos_camera_aim)(uint64_t cam, float *yaw, float *pitch);   /* (its yaw and pitch at each update: 1 when it set them) */
void hos_mouse_camera(uint64_t cam) {
    if (!cam) return;
    camera_state_note(cam);
    /* (read at every update, whatever the camera's state or the row: a load may pass while another camera has the view) */
    const int settling_now = settling();
    {   /* ((Triforce) the R Stick Mode C buttons' first person (host/oot_first_person.c): the camera's own yaw turned with the view, by the
           offset between it and the camera's way when first person began, so it is behind Link when first person ends */
        int oot_fp_yaw(double *yaw_deg, double *view0_deg, unsigned *begun);
        static unsigned for_begun;
        static double off;
        double yaw, view0;
        unsigned begun;
        if (looks_like_camera(cam) && oot_fp_yaw(&yaw, &view0, &begun)) {
            if (begun != for_begun) for_begun = begun, off = getf(cam + YAW_AT) - view0;
            float y = (float)(yaw + off);
            while (y > 180.0f) y -= 360.0f;
            while (y < -180.0f) y += 360.0f;
            putf(cam + YAW_AT, y);
            target_ok = 0;   /* (the mouse starts again from it) */
        }
    }
    {   /* (an aim's own angles for the camera (VR's hookshot: host/vr_game.c), set where it registers it) */
        float y = getf(cam + YAW_AT), p = getf(cam + PITCH_AT);
        if (hos_camera_aim && looks_like_camera(cam) && hos_camera_aim(cam, &y, &p)) {
            const float lo = getf(cam + LIMITS_AT), hi = getf(cam + LIMITS_AT + 4);
            p = p < lo ? lo : p > hi ? hi : p;
            putf(cam + YAW_AT, y), putf(cam + PITCH_AT, p);
            target_ok = 0;
        }
    }
    {   /* ((Triforce) the R Stick Mode C buttons' follow camera, the N64's: the view eased round behind Link (host/oot_camera_follow.c) */
        int hos_oot_camera_follow(uint64_t cam);
        void hos_oot_ess_frame(void);   /* (ESS Turning's steps, host/oot_ess.c) */
        if (!settling_now) hos_oot_ess_frame();
        if (looks_like_camera(cam) && !settling_now && hos_oot_camera_follow(cam)) target_ok = 0;
    }
    /* (no recording written or played: as before, the mouse camera's row first, and nothing of the guest's read while it is
       off. With one, every update goes through it, the native camera on or not) */
    const int recorded = hos_input_movie_active();
    int native = recorded ? -1 : native_on();
    /* ((Triforce, 12-04) the Camera follows again row (above): whatever the mouse camera's row says; nothing of the guest's
       read while the row is Off, and none of it during an input recording (its own decisions) */
    if (!recorded && follow_after_ms() > 0 && looks_like_camera(cam)) camera_follow_again(cam);
    {   /* ((Triforce, 11-28) HOS_LAB_YAW_LOG=1, the lab's: the camera's yaw every 60th update, to see it follow Link */
        static int on = -1, n;
        if (on < 0) on = getenv("HOS_LAB_YAW_LOG") != NULL;
        if (on && !recorded && looks_like_camera(cam) && (n++ % 60) == 0) hos_log("camera: yaw %.1f", (double)getf(cam + YAW_AT));
    }
    if (!native || !looks_like_camera(cam)) return;
    MovieCam mc;
    int movie = -1;   /* (-1 none, 0 recording, 1 playing) */
    if (recorded) {
        /* (the state block as the update begins, +0x178 on (LIMITS_AT .. YAW_AT and past it): the camera's fingerprint, put
           back there by HOS_INPUT_SYNC; and the object the camera's update reads what it eases to from) */
        uint64_t source;
        memcpy(&source, GP(MOVIE_VIEW_INPUTS), 8);
        uint32_t *inputs = source >= 0x80000000ULL && source + MOVIE_VIEW_IN_AT + 4 * MOVIE_VIEW_IN_WORDS < HOS_GUEST_SPACE ?
                           (uint32_t *)GP(source + MOVIE_VIEW_IN_AT) : NULL;
        movie = hos_input_movie_cam_begin(&mc, (uint32_t *)GP(cam + MOVIE_VIEW_AT), inputs);
    }
    if (native < 0) native = movie == 1 ? mc.native : native_on();
    /* ((Triforce, 11-28) #bug-tracker "Left Stick no longer turns the camera" (mouse_camera=1, a Switch Pro Controller): the
       angles below are put back every frame so that the mouse's view does not drift back toward Link, which also undid the
       game's own following for a player on a controller, captured mouse or not ("a tiny bit of jerky camera motion, then it
       stops", until ZL). Now held only while the keys or the mouse were used last (nn_hid.c hos_input_last): after a
       controller the game follows Link as it does, and the mouse moved again takes the camera from where it is. A replay
       has the recording's decision (mc.native) */
    if (movie != 1 && native && hos_input_last() == 2) {
        int32_t dx, dy;
        if (hos_mouse_take(&dx, &dy) && (dx || dy)) {
            hos_mouse_give_back(dx, dy);
            hos_input_mouse_used();
        } else {
            native = 0;
        }
    }
    if (movie == 0) mc.native = (uint8_t)native;
    if (!native) {
        target_ok = 0;   /* (the mouse's next turn starts from the camera as the game left it) */
        if (movie >= 0) hos_input_movie_cam_end(&mc);   /* (recorded: also a replay's, when it is recorded too) */
        return;
    }
    /* Only while it is the view: following Link (3) or turned by the player (4). Aiming the slingshot in first person
       leaves this camera updating with its state 0 while another one draws (traced at Hyrule Castle); shops are reported
       the same. In any other state the mouse is the right stick, which those views turn by (the hook counts as not
       run, so hos_mouse_native gives -1) */
    uint32_t state;
    memcpy(&state, GP(cam + STATE_AT), 4);
    if (state != 3 && state != 4) {
        /* (at once: the stick takes the next motion, not one burst once the 150 ms run out) */
        InterlockedExchange64(&last_hook_ns, 0);
        target_ok = 0;   /* the game's angles may change while another camera owns the view */
        /* (each state seen leaving the mouse to the stick, once: what another view, Z-targeting, climbing or swimming,
           is, to add here if one of them should turn with the mouse) */
        static uint32_t said[8];
        static int nsaid;
        int seen = 0;
        for (int i = 0; i < nsaid; i++) seen |= said[i] == state;
        if (!seen && nsaid < 8) {
            said[nsaid++] = state;
            hos_log("mouse native: camera state %u: the mouse is the right stick", state);
        }
        if (movie >= 0) hos_input_movie_cam_end(&mc);
        return;
    }
    InterlockedExchange64(&last_hook_ns, hos_now_ns());
    InterlockedExchange(&last_state, geti(cam + STATE_AT));
    const int free = movie == 1 ? mc.free : free_look(), held = movie == 1 ? mc.held : stick_held != 0;
    if (movie == 0) mc.free = (uint8_t)free, mc.held = (uint8_t)held;
    if (!free) {   /* (a menu, an item wheel, a lock-on, the bow: the game's camera, and the motion is the right stick's, nn_hid.c) */
        target_ok = 0;
        if (movie >= 0) hos_input_movie_cam_end(&mc);
        return;
    }
    if (InterlockedExchange64(&last_camera, (LONG64)cam) != (LONG64)cam && cameras_seen++ < 8)
        hos_log("mouse native: the player camera at %#llx turns with the mouse", (unsigned long long)cam);
    /* (a new camera, one the game's own stick turned, or a new map's: its angles now are where the mouse starts from) */
    if (!target_ok || own_camera != cam || held || (movie != 1 && settling_now)) {
        own_camera = cam;
        target_yaw = getf(cam + YAW_AT);
        target_pitch = getf(cam + PITCH_AT);
        target_ok = 1;
    }
    float dyaw = 0, dpitch = 0;
    int moved = 0;
    if (movie == 1) {   /* (a replay: the recording's turn at this update) */
        moved = mc.moved, dyaw = mc.dyaw, dpitch = mc.dpitch;
    } else {
        int32_t dx, dy, sx, sy;
        if (hos_mouse_take(&dx, &dy) && (dx || dy)) {
            const double k = DEG_PER_COUNT * hos_mouse_sens;
            dyaw = (float)((invert_x() ? -dx : dx) * k);
            dpitch = (float)((invert_y() ? -dy : dy) * k);
            moved = 1;
        }
        if (hos_script_mouse_take(&sx, &sy)) {   /* ((Triforce) a test script's motion, MX= and MY=: nn_hid.c) */
            const double k = DEG_PER_COUNT * hos_mouse_sensitivity();
            dyaw += (float)((invert_x() ? -sx : sx) * k);
            dpitch += (float)((invert_y() ? -sy : sy) * k);
            moved = 1;
        }
    }
    if (moved) {
        target_yaw -= dyaw;
        target_pitch += dpitch;
        const float lo = getf(cam + LIMITS_AT), hi = getf(cam + LIMITS_AT + 4);
        while (target_yaw > 180.0f) target_yaw -= 360.0f;
        while (target_yaw < -180.0f) target_yaw += 360.0f;
        if (target_pitch < lo) target_pitch = lo;
        if (target_pitch > hi) target_pitch = hi;
        if ((++applied & 4095) == 1)
            hos_log("mouse native: %lld moves applied; pitch %.2f yaw %.2f", applied, target_pitch, target_yaw);
    }
    if (movie == 0) mc.moved = (uint8_t)moved, mc.dyaw = dyaw, mc.dpitch = dpitch;
    if (movie >= 0) hos_input_movie_cam_end(&mc);
    /* (put back every frame: the camera eases and follows by itself inside one, but none of that adds up to a view that
       drifts back toward Link while the mouse is the camera) */
    putf(cam + YAW_AT, target_yaw), putf(cam + PITCH_AT, target_pitch);
}

/* With each read of the controller (nn_hid.c, the game's threads): 0 if the mouse is not captured, 1 if the camera takes
   its motion (hos_mouse_camera), -1 if the game does not give the camera free control now (a menu, an item wheel, a
   lock-on, the bow, the wheels, no player camera: the right stick takes it) */
int hos_mouse_native(void) {
    static int said;
    if (!said) said = 1, hos_log("mouse native: on (the menu's Mouse camera, or HOS_MOUSE_NATIVE)");
    if (!free_look()) return -1;
    int32_t dx, dy;
    const int captured = hos_mouse_take(&dx, &dy);   /* (only to know the capture: the motion is the camera's) */
    if (dx || dy) hos_mouse_give_back(dx, dy);
    return captured ? 1 : 0;
}
