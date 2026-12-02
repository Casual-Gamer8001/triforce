/* (Triforce) The Shield button row (0 none, the game's controls; 1 ZR; HOS_SHIELD_BUTTON=none|zr over it). ZR: in free play
   (vr_game_free_play: not paused, no conversation or cutscene, Link in no scripted state) a press of ZR is kept from the
   game: it no longer uses the item on ZR. The Assignable D-Pad's and the radial menus' presses of ZR come after
   (host/nn_hid.c), so theirs still use it. A press is decided at its start for its whole length; out of free play it is
   the game's. In a VR session ZR is the hand controllers' item button: left as it is.
   ZR is the shield instead: the ZL split on (host/vr_game.c hos_oot_lock_button), ZR held in free play is the game's ZL
   for Link's guard and Z stance, nothing locked on. ZL is the lock-on button alone, as the N64's Z: kept from the game in
   free play (no stance, so no shield), Link strafing as with it while the stick moves him (vr_game_strafe), the camera
   turned behind him as ZL does (hos_oot_shield_camera); ZR and ZL together are the game's ZL. In a VR session
   the split is Full Gesture's hands' own, whatever this row (host/vr_game.c vr_pad_read). The shield alone (ZR without ZL)
   holds Link where he stands, as the N64's R did (the left stick none); while ZL is held the right stick is kept from the game
   (no aim, no camera turn). The shield alone's aim follows where the left stick points (Link stands, the stick his no more;
   the right stick then the R Stick Mode's C buttons' or nothing's), each axis easing
   there, back to the middle when it is let go (shield_aim): the game keeps it in Link's component 109 at +0x430, a world
   direction (not a number while the shield is down) that it turns by his rotation (his actor's +0x328, by rows) into the aim
   his component 64 holds at +0x1368 (f_80609d00); within its reach, 50 degrees to either side, 40 up, 60 down. The
   game's own aim is steered there by a right stick made here, the camera turning with it. With the Shield crouch
   row on he crouches behind the shield alone (host/vr_body.c shield_crouch), not in the game's own CrouchGuard, and the
   sword's press there (Y, or B with the Sword button B) is a stab, with no stick (the stick ahead walks him in the stance):
   Link's attack's kind (component 107 +0x1780: 0 a slash, 5 the thrust, as the stance and the stick ahead make it) set to the
   thrust and his combo counter (+0x177c) back to its start from the press until the attack begins (his state past the
   stance and its wind-up, ChargeWait), and Link held where he was at the press until it is over (his state no longer the one
   it began in; STAB_NS at most): the game's every new transform of his (f_80156ae0, nx2/oot_patches.py patch_status_screen)
   given that place across the ground (hos_oot_stab_hold).
   The HUD's ZR item (its box, the boxes that scroll, the ZR under it) is hidden meanwhile: the player's status screen, as it
   sets up its D-pad (f_833dad80 from 0x83416308, nx2/oot_patches.py patch_status_screen: x19 the screen, x0 the D-pad), has
   its panes found by name (f_8045e1e0, the screen's layout at +0x28: status_panes, or HOS_STATUS_HIDE=name,name...), and
   bit 0 of each pane's flags (+168, its visibility) is cleared while the row is ZR, put back once it is not. Its D-pad's
   N_NaviInvalidIcon_00 (Navi with nothing to say) is found too, for the R Stick Mode's C buttons' Navi: hos_navi_has_advice.
   HOS_SHIELD_BUTTON_LOG (set): each press kept, in the log. */
#include "hos.h"
#include "../gpu/vk/vk_api.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

int rx_option(int id, int otherwise);
int hos_ini_option(const char *key, int otherwise);
int vr_game_free_play(void);   /* host/vr_game.c */
int vr_session_on(void);

#define PAD_B (1ull << 1)    /* HidNpadButton */
#define PAD_Y (1ull << 3)
#define PAD_ZL (1ull << 8)
#define STAB_NS 600000000ull
int hos_sword_button_b(void);   /* host/oot_sword_button.c */
#define PAD_ZR (1ull << 9)
void vr_game_zl_split(int on);   /* host/vr_game.c */
void vr_game_lock_button(int held);
uint64_t vr_game_link_component(int n);
uint64_t vr_game_link_actor(void);
uint64_t vr_game_link_c107(void);
void vr_game_strafe(void);
#include <math.h>
#define STATUS_SETUP_RET 0x8341630cULL

static int readable(uint64_t a, uint64_t n) {
    return a >= HOS_HEAP_BASE && a - HOS_HEAP_BASE < hos_heap_size && n <= hos_heap_size - (a - HOS_HEAP_BASE);
}
static uint64_t ld64(uint64_t a) { return readable(a, 8) ? *(const uint64_t *)GP(a) : 0; }

/* the status screen's panes of the ZR item, as found at its setup (the item's box, the boxes that scroll beside it, the ZR under
   it, the item bar's page boxes beside the R); which of them this hid */
static const char *const status_panes[] = {"Pa_SelectItem_00", "N_SubItem_00", "N_SubItem_01", "T_ShortCut_00",
                                           "P_PageIcon_00", "P_PageIcon_01", "P_PageIcon_02", "P_PageIcon_03"};
#define MAX_PANES 16
static volatile uint64_t g_screen, g_layout, g_dpad;
static uint64_t g_pane[MAX_PANES];
static int g_panes, g_hid[MAX_PANES];
static uint64_t g_navi_invalid;   /* (Pa_GuideCross_00/N_NaviInvalidIcon_00: shown while Navi has nothing to say) */
static volatile int g_stab_hold;   /* (a crouched stab: Link kept at g_stab_at, its x and z) */
static float g_stab_at[3];
static volatile int g_guard_alone, g_lock_alone;   /* ZR's shield held without ZL: no move, no camera turn; ZL without ZR */
int64_t hos_now_ns(void);

/* the row: the menu's once the renderer answers, the options file's before, the test switch over both */
static int setting(void) {
    static int env = -2, file = -1;
    if (env == -2) {
        const char *e = getenv("HOS_SHIELD_BUTTON");
        env = !e ? -1 : !strcmp(e, "zr") ? 1 : 0;
    }
    if (env >= 0) return env;
    if (file < 0) file = hos_ini_option("shield_button", 0);
    return rx_option(HOS_OPT_SHIELD_BUTTON, file) == 1;
}

static int setting(void);

/* the panes hidden while the row is ZR, shown again when not; only while the screen they were found in is still that one */
static void status_apply(void) {
    static volatile int busy;
    if (__atomic_exchange_n(&busy, 1, __ATOMIC_ACQUIRE)) return;
    const uint64_t screen = g_screen;
    const int hide = setting() && !vr_session_on();
    if (screen && ld64(screen + 0x28) == g_layout && ld64(screen + 0x330) == g_dpad)
        for (int i = 0; i < g_panes; i++) {
            if (!readable(g_pane[i] + 168, 4)) continue;
            uint32_t *flags = (uint32_t *)GP(g_pane[i] + 168);
            if (hide && (*flags & 1)) *flags &= ~1u, g_hid[i] = 1;
            else if (!hide && g_hid[i]) *flags |= 1u, g_hid[i] = 0;
        }
    __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
}

/* Navi has something to say: the HUD's D-pad's pane for her having nothing not shown (bit 0 of its flags), in the screen it was
   found in; 1 when it cannot be told (she shows, as before) */
int hos_navi_has_advice(void) {
    const uint64_t screen = g_screen, pane = g_navi_invalid;
    if (!screen || !pane || ld64(screen + 0x28) != g_layout || ld64(screen + 0x330) != g_dpad || !readable(pane + 168, 4)) return 1;
    const int advice = !(*(const uint32_t *)GP(pane + 168) & 1);
    static int was = -1;
    if (advice != was && getenv("HOS_SHIELD_BUTTON_LOG")) hos_log("shield button: Navi %s", advice ? "has something to say" : "has nothing");
    was = advice;
    return advice;
}

/* f_833dad80's head, the HUD's D-pad set up: from the status screen's setup, its panes of the ZR item found */
void hos_oot_status_screen(Ctx *c) {
    if (c->x[30] != STATUS_SETUP_RET) return;
    const uint64_t screen = c->x[19], layout = ld64(screen + 0x28);
    const A64Fn find = a64_lookup(0x8045e1e0ULL);
    if (!layout || !find) return;
    char list[512];
    const char *e = getenv("HOS_STATUS_HIDE");
    if (e) snprintf(list, sizeof list, "%s", e);
    else {
        list[0] = 0;
        for (size_t i = 0; i < sizeof status_panes / sizeof *status_panes; i++)
            strncat(list, status_panes[i], sizeof list - strlen(list) - 2), strcat(list, ",");
    }
    g_screen = 0, g_panes = 0;
    for (char *name = strtok(list, ","); name && g_panes < MAX_PANES; name = strtok(NULL, ",")) {
        const Ctx saved = *c;
        c->x[31] = (c->x[31] - 0x100) & ~0xfULL;
        const uint64_t at = c->x[31] + 0x80;
        for (size_t i = 0; i <= strlen(name) && i < 0x70; i++) recomp_store8(c, at + i, (uint8_t)name[i]);
        c->x[0] = layout, c->x[1] = at;
        find(c);
        const uint64_t pane = c->x[0];
        *c = saved;
        if (getenv("HOS_SHIELD_BUTTON_LOG")) hos_log("shield button: the status screen's %s: pane %#llx", name, (unsigned long long)pane);
        if (pane) g_pane[g_panes] = pane, g_hid[g_panes] = 0, g_panes++;
    }
    {   /* (the D-pad's Navi with nothing to say, a pane of its part) */
        static const char name[] = "Pa_GuideCross_00/N_NaviInvalidIcon_00";
        const Ctx saved = *c;
        c->x[31] = (c->x[31] - 0x100) & ~0xfULL;
        const uint64_t at = c->x[31] + 0x80;
        for (size_t i = 0; i < sizeof name; i++) recomp_store8(c, at + i, (uint8_t)name[i]);
        c->x[0] = layout, c->x[1] = at;
        find(c);
        g_navi_invalid = c->x[0];
        *c = saved;
        if (getenv("HOS_SHIELD_BUTTON_LOG")) hos_log("shield button: the HUD's Navi-has-nothing pane %#llx", (unsigned long long)g_navi_invalid);
    }
    g_layout = layout, g_dpad = c->x[0], g_screen = screen;
    status_apply();
}

int hos_shield_button_zr(void) { return setting(); }

int vr_game_rd(uint64_t a, void *out, size_t n);   /* host/vr_game.c */
int vr_game_poke(uint64_t a, const void *from, size_t n);
/* f_80156ae0, an actor's new transform (x0 the actor, x1 the 3x4 by rows): Link's kept at the crouched stab's place */
void hos_oot_stab_hold(Ctx *c) {
    if (!g_stab_hold) return;
    const uint64_t c107 = vr_game_link_c107();
    if (!c107 || c->x[0] != ld64(c107 + 0x18)) return;
    const float x = g_stab_at[0], z = g_stab_at[2];
    vr_game_poke(c->x[1] + 0xc, &x, 4), vr_game_poke(c->x[1] + 0x2c, &z, 4);
}

/* the Shield crouch row (HOS_SHIELD_CROUCH=0|1 over it) */
static int crouch_setting(void) {
    static int env = -2, file = -1;
    if (env == -2) env = getenv("HOS_SHIELD_CROUCH") ? atoi(getenv("HOS_SHIELD_CROUCH")) != 0 : -1;
    if (env >= 0) return env;
    if (file < 0) file = hos_ini_option("shield_crouch", 0);
    return rx_option(HOS_OPT_SHIELD_CROUCH, file) == 1;
}
/* host/vr_body.c's crouch, after every model's late bone pass: the shield alone with Shield crouch on, Link not in the game's
   own crouching guard (the child's Hylian Shield's, CrouchGuard); made at each pad read */
static volatile int g_crouch;
int hos_shield_crouching(void) { return g_crouch; }

/* f_82ea25b0, the player camera's update: with the lock-on alone (ZL, no stance), run with Link's ZL held bit on for its call, so
   it turns behind him as with the game's ZL */
int hos_oot_shield_camera(Ctx *c) {
    static __thread int inside;
    if (inside || !g_lock_alone) return 0;
    const uint64_t c107 = vr_game_link_c107(), held = ld64(c107 + 0x50);
    const A64Fn fn = a64_lookup(0x82ea25b0ULL);
    if (!c107 || !fn || !readable(held, 1)) return 0;
    uint8_t *h = (uint8_t *)GP(held);
    const uint8_t hw = *h & 4;
    *h |= 4;
    inside = 1;
    fn(c);
    inside = 0;
    *h = (uint8_t)((*h & ~4) | hw);
    return 1;
}

/* the shield alone's aim, where the left stick points (its reach scaled by how far it is pushed; let go, the middle; Link stands,
   the left stick his no more), each axis on its own: the game's own aim steered there by a right stick made here, which turns
   the camera with it. The player's own right stick is then the C buttons' (hos_shield_right_stick), else nothing's */
static int32_t g_own_right[2];
static volatile int g_own_right_set;
int hos_shield_right_stick(int32_t out[2]) {
    if (!g_own_right_set) return 0;
    out[0] = g_own_right[0], out[1] = g_own_right[1];
    return 1;
}
static void shield_aim(int32_t stick[4], const int32_t left[2]) {
    const uint64_t c109 = vr_game_link_component(109), actor = vr_game_link_actor();
    if (!c109 || !readable(c109 + 0x430, 12) || !readable(actor + 0x328, 36)) return;
    const float *w = (const float *)GP(c109 + 0x430);
    const float *r = (const float *)GP(actor + 0x328);   /* (his rotation by rows: local = r^T world) */
    if (!isfinite(w[0]) || !isfinite(w[1]) || !isfinite(w[2])) return;   /* (the shield down) */
    double l[3];
    for (int j = 0; j < 3; j++) l[j] = r[j] * w[0] + r[3 + j] * w[1] + r[6 + j] * w[2];
    const double side = fmax(-50.0, fmin(50.0, atan2(-l[0], l[2]) * 57.29578));
    const double up = fmax(-60.0, fmin(40.0, asin(fmax(-1.0, fmin(1.0, l[1]))) * 57.29578));   /* (degrees, right and up) */
    double sx = left[0] / 32767.0, sy = left[1] / 32767.0;
    if (sx * sx + sy * sy < 0.15 * 0.15) sx = sy = 0;
    const double want_side = sx * 50.0, want_up = sy > 0 ? sy * 40.0 : sy * 60.0;
    /* (the game's stick toward there: full at 15 degrees off and more, none within 1) */
    const double ds = want_side - side, du = want_up - up;
    const double px = fabs(ds) < 1.0 ? 0.0 : fmax(-1.0, fmin(1.0, ds / 15.0)), py = fabs(du) < 1.0 ? 0.0 : fmax(-1.0, fmin(1.0, du / 15.0));
    stick[2] = (int32_t)(px * 32767.0), stick[3] = (int32_t)(py * 32767.0);
}

/* The controller as the game is about to read it (host/nn_hid.c npad_states), before the radial menus' */
void hos_oot_shield_pad(uint64_t *buttons, int32_t stick[4]) {
    static uint64_t last;
    static int zr_kept, zl_mine;   /* (ZR's press the shield's; ZL's the lock-on's alone) */
    static uint64_t stab_until;
    const uint64_t now = *buttons, fresh = now & ~last;
    status_apply();
    g_guard_alone = g_lock_alone = 0;
    g_crouch = 0, g_stab_hold = 0;
    if (vr_session_on()) {   /* (the hands' split: vr_pad_read) */
        zr_kept = 0, last = now, g_own_right_set = 0;
        return;
    }
    vr_game_zl_split(setting());
    vr_game_lock_button(setting() && (now & PAD_ZL));
    if (!setting()) {
        zr_kept = 0, last = now, g_own_right_set = 0;
        return;
    }
    if (now & ~last & PAD_ZR) {
        zr_kept = vr_game_free_play();
        if (zr_kept && getenv("HOS_SHIELD_BUTTON_LOG")) hos_log("shield button: ZR kept from the items");
    }
    if (now & ~last & PAD_ZL) zl_mine = vr_game_free_play();
    if (!(now & PAD_ZR)) zr_kept = 0;
    if (!(now & PAD_ZL)) zl_mine = 0;
    last = now;
    if (zr_kept) *buttons = (now & ~PAD_ZR) | PAD_ZL;   /* (the guard: ZL, the split keeping it from the lock-on) */
    const int32_t left[2] = {stick[0], stick[1]};
    if (zr_kept && !(now & PAD_ZL)) stick[0] = stick[1] = 0, g_guard_alone = 1;
    int hos_rstick_c(void);   /* (host/radial_menu_game.c: R Stick Mode C Buttons keeps the stick from the game itself) */
    if (zl_mine && !hos_rstick_c()) stick[2] = stick[3] = 0;   /* (ZL held: the right stick turns neither the shield nor the camera) */
    g_own_right[0] = stick[2], g_own_right[1] = stick[3], g_own_right_set = g_guard_alone;
    if (g_guard_alone) shield_aim(stick, left);
    {
        const uint64_t c107 = g_guard_alone ? vr_game_link_c107() : 0;
        g_crouch = c107 && readable(c107 + 0x244, 12) && crouch_setting() && strncmp((const char *)GP(c107 + 0x244), "CrouchGuard", 11);
    }
    {   /* (crouched: the sword's presses stabs, from the first until the attack is over) */
        static int begun;
        static char attack_state[24];
        const uint64_t t = (uint64_t)hos_now_ns(), attack = PAD_Y | (hos_sword_button_b() ? PAD_B : 0);
        const uint64_t c107 = vr_game_link_c107(), actor = c107 ? ld64(c107 + 0x18) : 0;
        if (g_crouch && (fresh & attack) && !stab_until && readable(actor + 0x31c, 12))
            stab_until = t + STAB_NS, begun = 0, memcpy(g_stab_at, GP(actor + 0x31c), sizeof g_stab_at);
        if (stab_until && (!g_crouch || t >= stab_until)) stab_until = 0;
        if (stab_until && c107 && readable(c107 + 0x244, sizeof attack_state)) {
            const char *st = (const char *)GP(c107 + 0x244);
            if (!begun && strncmp(st, "LockOnWait", 10) && strncmp(st, "ChargeWait", 10)) {
                begun = 1, memcpy(attack_state, st, sizeof attack_state - 1);
                if (getenv("HOS_SHIELD_BUTTON_LOG")) hos_log("shield button: the crouched stab: %s, Link held", attack_state);
            } else if (begun && strncmp(st, attack_state, sizeof attack_state - 1)) {   /* (the attack over) */
                stab_until = 0;
                if (getenv("HOS_SHIELD_BUTTON_LOG")) hos_log("shield button: the crouched stab over (now %.20s)", st);
            }
        }
        if (stab_until && !begun && readable(c107 + 0x177c, 8)) {   /* (the thrust asked, the combo from its start) */
            *(int32_t *)GP(c107 + 0x177c) = 0;
            *(int32_t *)GP(c107 + 0x1780) = 5;
        }
        g_stab_hold = stab_until != 0;
    }
    if (zl_mine && !zr_kept) {   /* (the lock-on alone: no stance; the strafe while the stick moves him) */
        *buttons &= ~PAD_ZL, g_lock_alone = 1;
        if ((int64_t)stick[0] * stick[0] + (int64_t)stick[1] * stick[1] > (int64_t)6000 * 6000) vr_game_strafe();
    }
}
