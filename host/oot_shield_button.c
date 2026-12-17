/* (Triforce) The N64 Shield row (0 off, the game's controls; 1 on, ZR; HOS_SHIELD_BUTTON=none|zr over it). ZR: in free play
   (oot_game_free_play: not paused, no conversation or cutscene, Link in no scripted state) a press of ZR is kept from the
   game: it no longer uses the item on ZR. The Assignable D-Pad's and the radial menus' presses of ZR come after
   (host/nn_hid.c), so theirs still use it. A press is decided at its start for its whole length; out of free play it is
   the game's. In a VR session ZR is the hand controllers' item button: left as it is.
   ZR is the shield instead: the ZL split on (host/oot_pad.c hos_oot_lock_button), ZR held in free play is the game's ZL
   for Link's guard and Z stance, nothing locked on. ZL is the lock-on button alone, as the N64's Z: kept from the game in
   free play (no stance, so no shield), Link strafing as with it while the stick moves him (oot_strafe), the camera
   turned behind him as ZL does (hos_oot_shield_camera); ZR and ZL together are the game's ZL. In a VR session
   the split is Full Gesture's hands' own, whatever this row (host/vr_game.c vr_pad_read). The shield alone (ZR without ZL)
   holds Link where he stands, as the N64's R did (the left stick none); while ZL is held the right stick is kept from the game
   (no aim, no camera turn). The shield alone's aim follows where its stick points (the right; the left with the R Stick
   Mode's C buttons, Link standing, the right then theirs), each axis easing
   there, back to the middle when it is let go (shield_aim): the game keeps it in Link's component 109 at +0x430, a world
   direction (not a number while the shield is down) that it turns by his rotation (his actor's +0x328, by rows) into the aim
   his component 64 holds at +0x1368 (f_80609d00); within its reach, 50 degrees to either side, 40 up, 60 down. The
   shield's stick turns the camera as the game's right stick does. With the Shield crouch
   row on he crouches behind the shield alone (scripts/add_anims ShieldCrouch), not in the game's own CrouchGuard, and the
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
   Its N_Navi_00 (Navi's icon, flashing while she has something to say) is moved to the C buttons' up with the R Stick Mode's.
   ((Triforce) The standing roll: A, Link standing still with ZL, ZR or both held (the shield alone, crouched or not, or the Z
   stance: LockOnWait; ZL alone: Wait too), never with nothing held (the stance a slash leaves), and A's action none (component 107's +0x1850: no talk, check, open, Put Away...), rolls him ahead, the way he faces.
   The game's roll test (f_8081c350: x0 the actor, w1 bit 0 the Z stance's, w2 bit 0 a force past its A check) wants the stick
   past 0.95 of its tilt ([[+0xa0]]) even forced, and from Move within 90 degrees of his facing; Wait never asks it. So the
   press is kept from the game and, until the roll starts (ROLL_NS at most), the stick is pushed all the way toward his facing
   (from the camera's way: [[+0x90]], the stick's world yaw, is the camera's while the stick is let go) and the test is forced
   (hos_oot_roll_query, nx2/oot_patches.py patch_roll_query). The Shield crouch's pose waits while he rolls.
   HOS_SHIELD_BUTTON_LOG (set): each press kept, in the log; and the HUD's sides' moves (hos_oot_agony_place), as they change. */
#include "hos.h"
#include "../gpu/vk/vk_api.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

int rx_option(int id, int otherwise);
int hos_ini_option(const char *key, int otherwise);
int oot_game_free_play(void);   /* host/oot_game.c */
int vr_session_on(void);

#define PAD_A (1ull << 0)    /* HidNpadButton */
#define PAD_B (1ull << 1)
#define PAD_Y (1ull << 3)
#define PAD_ZL (1ull << 8)
#define STAB_NS 600000000ull
#define ROLL_NS 250000000LL   /* (the standing roll's window: the roll asked for until it starts, or this long) */
int hos_sword_button_b(void);   /* host/oot_sword_button.c */
#define PAD_ZR (1ull << 9)
void oot_zl_split(int on);   /* host/oot_pad.c */
void oot_lock_button(int held);
uint64_t oot_link_component(int n);
uint64_t oot_link_actor(void);
uint64_t oot_link_c107(void);
void oot_strafe(void);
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
static uint64_t g_cross;          /* (Pa_GuideCross_00: the game's D-pad, hidden with the Dpad row Off) */
static uint64_t g_agony;          /* (Pa_AgonyStone_00: the Stone of Agony's icon below it, raised into its place then) */
static uint64_t g_navi_node;      /* (Pa_GuideCross_00/N_Navi_00: Navi's icon, moved to the C buttons' up with the R Stick Mode's) */
static float g_navi_at[2];
static float g_agony_at[2];       /* (its place as the layout made it: +0x6c, +0x70) */
static float g_navi_put[2], g_agony_put[2];   /* (where we last put them) */
/* (a pane's place as the layout made it: a setup again finding it where we put it keeps the one it had) */
static void home_of(uint64_t pane, uint64_t was, float home[2], const float put[2]) {
    float now[2];
    memcpy(now, GP(pane + 0x6c), sizeof now);
    if (pane != was || now[0] != put[0] || now[1] != put[1]) memcpy(home, now, sizeof now);
}

static int g_cross_hid;
int hos_dpad_off(void);           /* host/radial_menu_game.c */
static volatile int g_stab_hold;   /* (a crouched stab: Link kept at g_stab_at, its x and z) */
static float g_stab_at[3];
static volatile int g_guard_alone, g_lock_alone;   /* ZR's shield held without ZL: no move, no camera turn; ZL without ZR */
static volatile int64_t g_roll_until;   /* (the standing roll's window: its test forced until then, 0 none) */
static int32_t g_roll_stick[2];         /* (the stick meanwhile: all the way toward his facing) */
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
    const int hide = setting() && !vr_session_on();   /* (not in a VR session: the shield is a hand's there, ZR the items') */
    if (screen && ld64(screen + 0x28) == g_layout && ld64(screen + 0x330) == g_dpad)
        for (int i = 0; i < g_panes; i++) {
            if (!readable(g_pane[i] + 168, 4)) continue;
            uint32_t *flags = (uint32_t *)GP(g_pane[i] + 168);
            if (hide && (*flags & 1)) *flags &= ~1u, g_hid[i] = 1;
            else if (!hide && g_hid[i]) *flags |= 1u, g_hid[i] = 0;
        }
    if (screen && ld64(screen + 0x28) == g_layout && ld64(screen + 0x330) == g_dpad && readable(g_cross + 168, 4)) {
        uint32_t *flags = (uint32_t *)GP(g_cross + 168);
        const int off = hos_dpad_off();
        if (off && (*flags & 1)) *flags &= ~1u, g_cross_hid = 1;
        else if (!off && g_cross_hid) *flags |= 1u, g_cross_hid = 0;
    }
    __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
}

static void pane_place(Ctx *c, uint64_t pane, float x, float y) {   /* (f_8022a3e0: the pane's own setter, its layout made again) */
    const float *now_at = (const float *)GP(pane + 0x6c);
    if (now_at[0] == x && now_at[1] == y) return;
    const A64Fn set = a64_lookup(0x8022a3e0ULL);
    if (!set) return;
    const Ctx saved = *c;
    c->x[0] = pane, c->x[30] = 0;
    memcpy(&c->vreg[0][0], &x, 4), memcpy(&c->vreg[1][0], &y, 4);
    memset(&c->vreg[2][0], 0, 4);
    set(c);
    *c = saved;
}
int hos_rstick_c(void);   /* host/radial_menu_game.c */
int hos_dpad_navi(void);
int hos_wide_ui_moved(uint64_t pane, float *dx, float *dy);   /* host/hos_wide_ui.c */
float hos_wide_ui_side(void);
const MkwVkRadialMenu *rx_radial_menu(void);                  /* host/rx_backend.c */
/* on the game's thread each frame (host/oot_sword_button.c's A action hook): Navi's icon at the C buttons' up with the R Stick
   Mode's (the move in the layout's units, from the D-pad's right), back where the layout put it otherwise; the Stone of Agony's
   icon raised into the D-pad's place while the Dpad row is Off, back otherwise.
   ((Triforce) The HUD position's Screen edges (host/hos_wide_ui.c) moves the HUD's side panes out to a wider screen's sides.
   The D-pad goes as its plan has it (left with Navi beside it; where it is while Navi is away at the C buttons' up, its part
   then reaching across the middle); the C buttons go out right as far as the ZR item's side does, and Navi with them, past
   whatever her D-pad's move gave her. The renderer is told both sides' moves, where it draws the D-pad's items and the C
   buttons (gpu/vk/radial_menu.h radial_menu_hud_moves, vk_menu.cpp hud_map) */
void hos_oot_agony_place(Ctx *c) {
    const uint64_t screen = g_screen;
    if (!screen || ld64(screen + 0x28) != g_layout || ld64(screen + 0x330) != g_dpad) return;
    float side[4] = {0.0f, 0.0f, hos_wide_ui_side(), 0.0f};   /* (the D-pad's move, x and y; the C buttons') */
    hos_wide_ui_moved(g_cross, &side[0], &side[1]);
    if (g_navi_node && readable(g_navi_node + 0x6c, 8)) {
        /* (the C buttons' up over the ZR item's place with the Shield button ZR; under the ZR item otherwise, the C buttons there
           127.5 lower and 2.5 further left at 720p: 3 of the layout's units to a pixel) */
        /* (the Assignable+Navi D-pad's up: from its right, about 35 left and 9 up at 720p, the renderer's D-pad 36 under the game's) */
        const int zr = setting(), cbtn = hos_rstick_c(), up = !cbtn && hos_dpad_navi();
        /* (at the C buttons, 1 left and 7.2 up of 720p's pixels more: their middle, 1% of the screen higher) */
        float dx = cbtn ? (zr ? 3155.0f : 3154.5f) : up ? -106.0f : 0.0f, dy = cbtn ? (zr ? 306.0f : -6.9f) : up ? 28.0f : 0.0f;
        if (cbtn) {   /* (her own move as the plan has it, her D-pad's when she is not noted) */
            float nx, ny;
            if (!hos_wide_ui_moved(g_navi_node, &nx, &ny)) nx = side[0], ny = side[1];
            dx += side[2] - nx, dy += side[3] - ny;
        }
        g_navi_put[0] = g_navi_at[0] + dx, g_navi_put[1] = g_navi_at[1] + dy;
        {
            static float told[4];
            const float now[4] = {g_navi_at[0], g_navi_at[1], g_navi_put[0], g_navi_put[1]};
            if (memcmp(now, told, sizeof now))
                memcpy(told, now, sizeof now), hos_log("shield button: Navi's icon from %.1f %.1f to %.1f %.1f (it was at %.1f %.1f)", now[0],
                                                       now[1], now[2], now[3], ((const float *)GP(g_navi_node + 0x6c))[0],
                                                       ((const float *)GP(g_navi_node + 0x6c))[1]);
        }
        pane_place(c, g_navi_node, g_navi_put[0], g_navi_put[1]);
    }
    if (g_agony && readable(g_agony + 0x6c, 8)) {
        static const float up = 312.5f;   /* (the D-pad's room, in the pane's units) */
        g_agony_put[0] = g_agony_at[0], g_agony_put[1] = g_agony_at[1] + (hos_dpad_off() ? up : 0.0f);
        pane_place(c, g_agony, g_agony_put[0], g_agony_put[1]);
    }
    const MkwVkRadialMenu *w = rx_radial_menu();
    if (w && w->hud_moves) w->hud_moves(side[0], side[1], side[2], side[3]);
    static int log_moves = -1;
    if (log_moves < 0) log_moves = getenv("HOS_SHIELD_BUTTON_LOG") != NULL;
    static float told[4];
    if (log_moves && memcmp(side, told, sizeof told)) {
        memcpy(told, side, sizeof told);
        hos_log("shield button: the HUD's sides moved: the D-pad %.1f %.1f, the C buttons %.1f %.1f (canvas units)", side[0], side[1],
                side[2], side[3]);
    }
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
    {   /* (the Stone of Agony's icon, for the Dpad row's Off: its place kept) */
        static const char name[] = "Pa_AgonyStone_00";
        const Ctx saved = *c;
        c->x[31] = (c->x[31] - 0x100) & ~0xfULL;
        const uint64_t at = c->x[31] + 0x80;
        for (size_t i = 0; i < sizeof name; i++) recomp_store8(c, at + i, (uint8_t)name[i]);
        c->x[0] = layout, c->x[1] = at;
        find(c);
        const uint64_t was = g_agony;
        g_agony = readable(c->x[0] + 0x6c, 8) ? c->x[0] : 0;
        if (g_agony) home_of(g_agony, was, g_agony_at, g_agony_put);
        *c = saved;
        if (getenv("HOS_SHIELD_BUTTON_LOG"))
            hos_log("shield button: the HUD's Stone of Agony pane %#llx at %.1f %.1f", (unsigned long long)g_agony, g_agony_at[0], g_agony_at[1]);
    }
    {   /* (Navi's icon, for the R Stick Mode's C buttons: its place kept) */
        static const char name[] = "Pa_GuideCross_00/N_Navi_00";
        const Ctx saved = *c;
        c->x[31] = (c->x[31] - 0x100) & ~0xfULL;
        const uint64_t at = c->x[31] + 0x80;
        for (size_t i = 0; i < sizeof name; i++) recomp_store8(c, at + i, (uint8_t)name[i]);
        c->x[0] = layout, c->x[1] = at;
        find(c);
        const uint64_t was = g_navi_node;
        g_navi_node = readable(c->x[0] + 0x6c, 8) ? c->x[0] : 0;
        if (g_navi_node) home_of(g_navi_node, was, g_navi_at, g_navi_put);
        if (g_navi_node) hos_log("shield button: the HUD set up, Navi's icon %#llx (it was %#llx) at %.1f %.1f, kept as %.1f %.1f",
                                 (unsigned long long)g_navi_node, (unsigned long long)was, ((const float *)GP(g_navi_node + 0x6c))[0],
                                 ((const float *)GP(g_navi_node + 0x6c))[1], g_navi_at[0], g_navi_at[1]);
        *c = saved;
        if (getenv("HOS_SHIELD_BUTTON_LOG"))
            hos_log("shield button: the HUD's Navi icon %#llx at %.1f %.1f", (unsigned long long)g_navi_node, g_navi_at[0], g_navi_at[1]);
    }
    {   /* (the game's D-pad itself, for the Dpad row's Off) */
        static const char name[] = "Pa_GuideCross_00";
        const Ctx saved = *c;
        c->x[31] = (c->x[31] - 0x100) & ~0xfULL;
        const uint64_t at = c->x[31] + 0x80;
        for (size_t i = 0; i < sizeof name; i++) recomp_store8(c, at + i, (uint8_t)name[i]);
        c->x[0] = layout, c->x[1] = at;
        find(c);
        g_cross = c->x[0], g_cross_hid = 0;
        *c = saved;
        if (getenv("HOS_SHIELD_BUTTON_LOG")) hos_log("shield button: the HUD's D-pad pane %#llx", (unsigned long long)g_cross);
    }
    g_layout = layout, g_dpad = c->x[0], g_screen = screen;
    status_apply();
}

int hos_shield_button_zr(void) { return setting(); }

/* Navi has something to say: her glow on the HUD's Navi icon (N_Navi_00, +0x334: 1 while she glows, 0 not), in the screen it was
   found in; 1 when it cannot be told */
int hos_navi_has_advice(void) {
    const uint64_t screen = g_screen, pane = g_navi_node;
    if (!screen || !pane || ld64(screen + 0x28) != g_layout || ld64(screen + 0x330) != g_dpad || !readable(pane + 0x334, 4)) return 1;
    return *(const float *)GP(pane + 0x334) > 0.5f;
}

/* Link locked on to a target, as f_808fab60 decides his weapon mode: his component 43's lock state ([+264] but bit 0) 2, its
   list (+120 its count, +128 its entries) a first one */
int hos_lock_target(void) {
    const uint64_t c43 = oot_link_component(43);
    if (!readable(c43 + 120, 152)) return 0;
    const uint64_t list = ld64(c43 + 128);
    return (*(const uint32_t *)GP(c43 + 264) & ~1u) == 2 && *(const uint32_t *)GP(c43 + 120) && ld64(list);
}

/* f_80c225d0, Link's stance and camera update (x0 his component 107), which makes his shield's animation's left and right from
   component 109's aim (+0x430, a world direction): with Right handed Link (his animations mirrored, host/oot_right_handed.c) run with that
   aim reflected across his facing (its part along his side, his rotation's first column, turned about) and put back after, so the
   mirrored animation turns the shield the way the aim is; the game's own aim and the Shield button's alike */
int hos_oot_stance_mirror(Ctx *c) {
    static __thread int inside;
    static int file = -1;
    if (file < 0) file = hos_ini_option("right_handed_link", 0);
    if (inside || !rx_option(HOS_OPT_RIGHT_HANDED, file)) return 0;
    const uint64_t c107 = oot_link_c107(), actor = oot_link_actor(), c109 = oot_link_component(109);
    const A64Fn fn = a64_lookup(0x80c225d0ULL);
    {
        static int told;
        if (!told && getenv("HOS_SHIELD_BUTTON_LOG") && c107)
            told = 1, hos_log("shield button: the stance update's x0 %#llx, Link's component 107 %#llx", (unsigned long long)c->x[0],
                              (unsigned long long)c107);
    }
    if (!c107 || c->x[0] != c107 || !fn || !readable(c109 + 0x430, 12) || !readable(actor + 0x328, 36)) return 0;
    float *w = (float *)GP(c109 + 0x430);
    if (!isfinite(w[0]) || !isfinite(w[1]) || !isfinite(w[2])) return 0;   /* (the shield down) */
    const float *r = (const float *)GP(actor + 0x328);
    const float side[3] = {r[0], r[3], r[6]};   /* (his x in the world: the rotation's first column, by rows) */
    const float was[3] = {w[0], w[1], w[2]};
    const float d = was[0] * side[0] + was[1] * side[1] + was[2] * side[2];
    for (int i = 0; i < 3; i++) w[i] = was[i] - 2 * d * side[i];
    inside = 1;
    fn(c);
    inside = 0;
    w[0] = was[0], w[1] = was[1], w[2] = was[2];
    return 1;
}

int oot_game_rd(uint64_t a, void *out, size_t n);   /* host/oot_game.c */
int oot_game_poke(uint64_t a, const void *from, size_t n);
/* f_80156ae0, an actor's new transform (x0 the actor, x1 the 3x4 by rows): Link's kept at the crouched stab's place */
void hos_oot_stab_hold(Ctx *c) {
    if (!g_stab_hold) return;
    const uint64_t c107 = oot_link_c107();
    if (!c107 || c->x[0] != ld64(c107 + 0x18)) return;
    const float x = g_stab_at[0], z = g_stab_at[2];
    oot_game_poke(c->x[1] + 0xc, &x, 4), oot_game_poke(c->x[1] + 0x2c, &z, 4);
}

/* ((Triforce) f_8081c350, the game's roll test (x0 the actor; w2 bit 0 forces it past its A check): Link's, in the standing
   roll's window, run forced; the window closed once it says yes (w0 1: the roll starts) */
int vr_session_on(void);
int hos_oot_roll_query(Ctx *c) {
    static __thread int inside;
    /* ((Triforce VR) never in a VR session: first person's eyes are on his neck, which a roll turns over (the sprint is the run) */
    if (!inside && c->x[0] && vr_session_on() && c->x[0] == oot_link_actor()) {
        c->x[0] = 0;
        return 1;
    }
    if (inside || !g_roll_until || !c->x[0] || c->x[0] != oot_link_actor()) return 0;
    const A64Fn fn = a64_lookup(0x8081c350ULL);
    if (!fn) return 0;
    c->x[2] |= 1;
    inside = 1;
    fn(c);
    inside = 0;
    if (c->x[0] & 1) g_roll_until = 0;
    return 1;
}

/* the Shield crouch row (HOS_SHIELD_CROUCH=0|1 over it) */
static int crouch_setting(void) {
    static int env = -2, file = -1;
    if (env == -2) env = getenv("HOS_SHIELD_CROUCH") ? atoi(getenv("HOS_SHIELD_CROUCH")) != 0 : -1;
    if (env >= 0) return env;
    if (file < 0) file = hos_ini_option("shield_crouch", 0);
    return rx_option(HOS_OPT_SHIELD_CROUCH, file) == 1;
}
/* the crouch (scripts/add_anims ShieldCrouch): the shield alone with Shield crouch on, Link not in the game's
   own crouching guard (the child's Hylian Shield's, CrouchGuard); made at each pad read */
static volatile int g_crouch;

/* f_82ea25b0, the player camera's update: with the lock-on alone (ZL, no stance), run with Link's ZL held bit on for its call, so
   it turns behind him as with the game's ZL */
int hos_oot_shield_camera(Ctx *c) {
    static __thread int inside;
    if (inside || !g_lock_alone) return 0;
    const uint64_t c107 = oot_link_c107(), held = ld64(c107 + 0x50);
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

/* the shield alone's aim: the game's own, from its right stick (the right stick; the left with the R Stick Mode's C buttons,
   Link standing, the left stick his no more). Let go, the stick is given the game toward the middle from where the game has
   the shield (component 109's world direction, his rotation by rows), so the game's own aim, and his head with it, eases back.
   With the C buttons the player's own right stick is theirs (hos_shield_right_stick) */
static int32_t g_own_right[2];
static volatile int g_own_right_set;
int hos_shield_right_stick(int32_t out[2]) {
    if (!g_own_right_set) return 0;
    out[0] = g_own_right[0], out[1] = g_own_right[1];
    return 1;
}
static void shield_aim(int32_t stick[4], const int32_t from[2]) {
    stick[2] = from[0], stick[3] = from[1];
    const double sx = from[0] / 32767.0, sy = from[1] / 32767.0;
    if (sx * sx + sy * sy >= 0.15 * 0.15) return;
    const uint64_t c109 = oot_link_component(109), actor = oot_link_actor();
    if (!c109 || !readable(c109 + 0x430, 12) || !readable(actor + 0x328, 36)) return;
    const float *w = (const float *)GP(c109 + 0x430), *r = (const float *)GP(actor + 0x328);
    if (!isfinite(w[0]) || !isfinite(w[1]) || !isfinite(w[2])) return;   /* (the shield down) */
    double l[3];
    for (int j = 0; j < 3; j++) l[j] = r[j] * w[0] + r[3 + j] * w[1] + r[6 + j] * w[2];
    const double side = atan2(l[0], l[2]) * 57.29578, up = asin(fmax(-1.0, fmin(1.0, l[1]))) * 57.29578;
    const double m = sqrt(side * side + up * up);
    if (m > 3.0) {
        const double push = fmin(1.0, fmax(0.56, m / 15.0)) / m;
        stick[2] = (int32_t)lround(side * push * 32767.0), stick[3] = (int32_t)lround(fmax(-1.0, fmin(1.0, -up * push * 2.0)) * 32767.0);
    }
}
/* f_8073a4a0, the game's copy of the shield's aim into component 109: the game's own */
int hos_oot_shield_aim(Ctx *c) {
    (void)c;
    return 0;
}

/* The controller as the game is about to read it (host/nn_hid.c npad_states), before the radial menus' */
static volatile int g_zl_held;   /* (ZL held at the last read, before the lock-on's split takes it: hos_shield_zl_held) */
int hos_shield_zl_held(void) { return g_zl_held; }
/* ((Triforce) the Shield crouch's own clips, ShieldCrouch and ShieldCrouchCaution: the game's shield stances with the legs crouched
   (scripts/add_anims, their names in Link's ASB's string pool). Each stance's SkelAnim node, the one naming the game's clip, names ours while he
   crouches and the game's again after: the name is read as the clip plays. Link's ASB: his component 8, +0x78, +0x10 (each
   checked by its vtable), +8. Without the clip (an ASB without the name), the game's stance */
/* (each of the game's stances and our crouched copy of it: near an enemy the game's Caution stance plays) */
static const char *const clip_pairs[2][2] = {{"LockOn_Wait_ShieldGuard", "ShieldCrouch"},
                                             {"LockOn_Wait_Caution_ShieldGuard", "ShieldCrouchCaution"}};
static int guest_ok(uint64_t a, uint64_t n) { return a >= HOS_HEAP_BASE && hos_guest_range(a, n); }
static uint64_t gld64(uint64_t a) { return guest_ok(a, 8) ? *(const uint64_t *)GP(a) : 0; }
static uint32_t gld32(uint64_t a) { return guest_ok(a, 4) ? *(const uint32_t *)GP(a) : 0; }
static uint32_t pool_find(const uint8_t *pool, uint32_t size, const char *name) {   /* (its offset in the pool, 0 none) */
    const size_t n = strlen(name) + 1;
    for (uint32_t i = 1; i + n <= size; i++)
        if (!pool[i - 1] && !memcmp(pool + i, name, n)) return i;
    return 0;
}
static void shield_clip(int on) {
#define CLIP_SLOTS 16
    static uint64_t asb, slot[2][CLIP_SLOTS];   /* (every node naming the clip: the game's tree names one in several) */
    static int slots[2];
    static uint32_t game[2], mine[2];
    const uint64_t actor = oot_link_actor(), comps = actor ? gld64(actor + 0x270) : 0, c8 = comps ? gld64(comps + 8 * 8) : 0;
    const uint64_t bind = gld64(c8) == 0x84c7a9a8ULL ? gld64(c8 + 0x78) : 0, res = gld64(bind) == 0x84c49bf0ULL ? gld64(bind + 0x10) : 0;
    const uint64_t a = gld64(res) == 0x84c49eb8ULL ? gld64(res + 8) : 0;
    if (!a || !guest_ok(a, 0x64) || memcmp(GP(a), "ASB \x1b\x04\0\0", 8)) return;
    if (a != asb) {   /* (his ASB, new: an age change, a level's load) */
        asb = a, slots[0] = slots[1] = 0;
        const uint32_t pool = gld32(a + 0x3c), size = gld32(a + 0x60), els = gld32(a + 0x14), el = gld32(a + 0x18);
        if (!guest_ok(a + pool, size) || !guest_ok(a + el, (uint64_t)els * 0x24)) return;
        const uint8_t *p = (const uint8_t *)GP(a + pool);
        for (int k = 0; k < 2; k++) {
            mine[k] = pool_find(p, size, clip_pairs[k][1]), game[k] = mine[k] ? pool_find(p, size, clip_pairs[k][0]) : 0;
            for (uint32_t i = 0; game[k] && i < els; i++) {
                const uint64_t e = a + el + (uint64_t)i * 0x24;
                if (*(const uint16_t *)GP(e) != 3) continue;
                const uint32_t prm = *(const uint32_t *)GP(e + 8);
                if (!guest_ok(a + prm, 8)) continue;
                const uint32_t v = *(const uint32_t *)GP(a + prm + 4);
                if (!(*(const uint32_t *)GP(a + prm) & 0x80000000u) && (v == game[k] || v == mine[k]) && slots[k] < CLIP_SLOTS)
                    slot[k][slots[k]++] = a + prm + 4;
            }
            if (getenv("HOS_SHIELD_BUTTON_LOG"))
                hos_log("shield button: Link's ASB at %#llx: %s %s, %d nodes", (unsigned long long)a, clip_pairs[k][1], mine[k] ? "found" : "not there", slots[k]);
        }
    }
    for (int k = 0; k < 2; k++)
        for (int j = 0; j < slots[k]; j++) {
            uint32_t *v = (uint32_t *)GP(slot[k][j]);
            const uint32_t want = on ? mine[k] : game[k];
            if (*v != want && (*v == game[k] || *v == mine[k])) *v = want;
        }
}

void hos_oot_shield_pad(uint64_t *buttons, int32_t stick[4]) {
    {
        void hos_oot_death_frame(uint64_t *buttons, int32_t stick[4]);
        hos_oot_death_frame(buttons, stick);   /* (host/oot_death.c: NetPlay's death, A its Respawn) */
    }
    static uint64_t last;
    static int zr_kept, zl_mine;   /* (ZR's press the shield's; ZL's the lock-on's alone) */
    static uint64_t stab_until;
    int hos_rstick_c(void);   /* (host/radial_menu_game.c: R Stick Mode C Buttons) */
    const uint64_t now = *buttons, fresh = now & ~last;
    g_zl_held = (now & PAD_ZL) != 0;
    /* (this read's flags, made here and each stored once at the end: the pad is read on several workers a frame, and the bone
       pass, the camera's and the stab's hooks would otherwise see them cleared on the way) */
    int guard = 0, lock = 0, crouch = 0, stab = 0;
    status_apply();
    /* ((Triforce VR) never in a VR session: both schemes have the shield in a hand, its trigger the lock-on (vk_xr.cpp), no
       crouch, Link free to move) */
    const int vr_own = vr_session_on();
    if (vr_own || !setting()) {   /* (in a VR session Full Gesture's split: vr_pad_read) */
        if (!vr_session_on()) oot_zl_split(0), oot_lock_button(0);
        zr_kept = 0, last = now, g_own_right_set = 0;
        g_guard_alone = g_lock_alone = g_crouch = g_stab_hold = 0;
        g_roll_until = 0;
        shield_clip(0);
        return;
    }
    oot_zl_split(1);
    oot_lock_button((now & PAD_ZL) != 0);
    if (now & ~last & PAD_ZR) {
        zr_kept = oot_game_free_play();
        if (zr_kept && getenv("HOS_SHIELD_BUTTON_LOG")) hos_log("shield button: ZR kept from the items");
    }
    if (now & ~last & PAD_ZL) zl_mine = oot_game_free_play();
    if (!(now & PAD_ZR)) zr_kept = 0;
    if (!(now & PAD_ZL)) zl_mine = 0;
    last = now;
    const int play = oot_game_free_play();   /* (a menu opened with ZR held: the stick and the buttons the menu's) */
    if (zr_kept && play) *buttons = (now & ~PAD_ZR) | PAD_ZL;   /* (the guard: ZL, the split keeping it from the lock-on) */
    const int32_t left[2] = {stick[0], stick[1]};
    if (zr_kept && play && !(now & PAD_ZL)) stick[0] = stick[1] = 0, guard = 1;
    if (zl_mine && !hos_rstick_c()) stick[2] = stick[3] = 0;   /* (ZL held: the right stick turns neither the shield nor the camera) */
    g_own_right[0] = stick[2], g_own_right[1] = stick[3], g_own_right_set = guard && hos_rstick_c();
    if (guard) {   /* (the shield's stick: the left with the C buttons, else the right) */
        const int32_t right[2] = {g_own_right[0], g_own_right[1]};
        shield_aim(stick, hos_rstick_c() ? left : right);
    }
    {   /* (not in the game's own CrouchGuard, nor while the standing roll rolls him) */
        const uint64_t c107 = guard ? oot_link_c107() : 0;
        const char *st = c107 && readable(c107 + 0x244, 12) ? (const char *)GP(c107 + 0x244) : NULL;
        crouch = st && crouch_setting() && strncmp(st, "CrouchGuard", 11) && strncmp(st, "Rolling", 7);
    }
    {   /* (crouched: the sword's presses stabs, from the first until the attack is over) */
        static int begun;
        static char attack_state[24];
        const uint64_t t = (uint64_t)hos_now_ns(), attack = PAD_Y | (hos_sword_button_b() ? PAD_B : 0);
        const uint64_t c107 = oot_link_c107(), actor = c107 ? ld64(c107 + 0x18) : 0;
        if (crouch && (fresh & attack) && !stab_until && readable(actor + 0x31c, 12))
            stab_until = t + STAB_NS, begun = 0, memcpy(g_stab_at, GP(actor + 0x31c), sizeof g_stab_at);
        if (stab_until && (!crouch || t >= stab_until)) stab_until = 0;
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
        stab = stab_until != 0;
    }
    if (zl_mine && !zr_kept) {   /* (the lock-on alone: no stance; the strafe while the stick moves him aside or back. Ahead, the
                                    game's forward sector (22.5 degrees each way), he runs straight ahead as without it, at the
                                    stick's whole tilt: full speed, off ledges) */
        *buttons &= ~PAD_ZL, lock = 1;
        const int64_t x = stick[0], y = stick[1];
        const int ahead = y > 0 && (x < 0 ? -x : x) * 1000 < y * 414;
        if (ahead) {
            const int64_t m = (int64_t)sqrt((double)(x * x + y * y));
            stick[0] = 0, stick[1] = (int32_t)(m > 32767 ? 32767 : m);
        } else if (x * x + y * y > (int64_t)6000 * 6000) oot_strafe();
    }
    {   /* (the standing roll: A, Link standing in the Z stance or with the lock-on alone, the stick let go, A's action none) */
        static int a_kept;   /* (the A press now held is the roll's: kept from the game) */
        const int64_t t = hos_now_ns();
        if (fresh & PAD_A) {
            a_kept = 0;
            const uint64_t c107 = oot_link_c107(), actor = c107 ? ld64(c107 + 0x18) : 0, yaw_at = c107 ? ld64(c107 + 0x90) : 0;
            const int held = guard || (now & PAD_ZL) != 0;   /* (the shield alone, ZL, or both: never with nothing held) */
            const int still = (int64_t)left[0] * left[0] + (int64_t)left[1] * left[1] < (int64_t)8000 * 8000;
            if (play && !stab && held && still && readable(c107 + 0x244, 12) && readable(c107 + 0x1850, 4) &&
                readable(actor + 0x328, 36) && readable(yaw_at, 4)) {
                const char *st = (const char *)GP(c107 + 0x244);
                const int standing = !strncmp(st, "LockOnWait", 11) || ((now & PAD_ZL) && !strncmp(st, "Wait", 5));
                if (standing && !*(const uint32_t *)GP(c107 + 0x1850)) {
                    /* (the stick's way from the camera's toward his facing: his rotation's third column, by rows) */
                    const float *r = (const float *)GP(actor + 0x328);
                    const double d = *(const float *)GP(yaw_at) - atan2(r[2], r[8]);
                    g_roll_stick[0] = (int32_t)lround(sin(d) * 32767.0), g_roll_stick[1] = (int32_t)lround(cos(d) * 32767.0);
                    g_roll_until = t + ROLL_NS, a_kept = 1;
                    if (getenv("HOS_SHIELD_BUTTON_LOG")) hos_log("shield button: A rolls (%s)", st);
                }
            }
        }
        if (!(now & PAD_A)) a_kept = 0;
        if (a_kept) *buttons &= ~PAD_A;
        if (g_roll_until && t >= g_roll_until) g_roll_until = 0;
        if (g_roll_until) stick[0] = g_roll_stick[0], stick[1] = g_roll_stick[1];
    }
    if (crouch) {   /* (crouched: no jump, X or B with the game's Swap Jump Controls; not B where it is the Sword button's stab) */
        extern volatile int hos_oot_jump_swapped;
        const int swapped = hos_oot_jump_swapped > 0;
        if (!(swapped && hos_sword_button_b())) *buttons &= ~(swapped ? PAD_B : 1ull << 2);
    }
    shield_clip(crouch);
    g_guard_alone = guard, g_lock_alone = lock, g_crouch = crouch, g_stab_hold = stab;
}
