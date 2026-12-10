/* (Triforce, the radial menus) The radial menus' and the Assignable D-Pad's side in the game (radial_menu_game.c): the
   renderer's radial menus (gpu/vk/radial_menu.cpp, through its table: rx_radial_menu) shown in place of the game's item
   bar, and what they put on Link. Ported from the contribution "radial menus and assignable D-pad" (against v0.6.0). */
#ifndef RADIAL_MENU_GAME_H
#define RADIAL_MENU_GAME_H
#include <stdint.h>

#include "hos.h"

/* nn_hid.c npad_states: the radial menus' part of a pad read (buttons, stick[0..1] left, [2..3] right), after the
   hold-to-toggle latch and before the Mods entry's, the sprint's and the cheats' parts; never for an input recording's read
   or while one is recorded (hos_input_movie_active) */
void hos_radial_pad_read(Ctx *c, uint64_t *buttons, int32_t stick[4]);
/* hos_main.c hos_oot_lift_player, at Link's update under the debug tools' lock: what the pad read asked of the game (an item
   on the game's own button, a gear put on, the pouch told) made through the game's own setters, as the Inventory page's
   edits are */
void hos_radial_player(Ctx *c);
/* oot_menu.c hos_oot_menu_tick, at the start of each menu screen's update: the HUD's D-pad's icons put off when the
   Assignable D-Pad comes on, on the HUD's own screen's update */
void hos_radial_screen_tick(Ctx *c, uint64_t screen);
/* oot_menu.c hos_oot_menu_focus, the same hook (f_802ed660, nx2/oot_patches.py patch_menu_focus): the pause menu's page and
   the pane that has the focus, read for the D-pad's puts from the Items and Equipment pages */
void hos_radial_menu_focus(uint64_t screen, uint64_t pane);
/* the sequence's open-screen (open 1) and close-screen (0) nodes, before they run (nx2/oot_patches.py patch_radial): 1 when
   the screen is the item bar's (ShortCut_00; not its background) and the radial menus are on (an open), or its open was
   left out here (a close): the node is marked done, the screen left alone */
int hos_radial_screen(Ctx *c, int open);
/* the HUD's D-pad's setup (f_833dad80) hands over its controller; hos_radial_dpad_icon, at the start of an animation's show
   (f_802f0f00) or frame (f_802f2d90): 1 when it is one of that D-pad's icons' and the Assignable D-Pad is on (the animation
   is put at its start, the icon off, instead). It also keeps the D-pad's own picture hidden while it is on */
void hos_radial_dpad_hud(uint64_t hud);
int hos_radial_dpad_icon(Ctx *c, uint64_t anim);

#endif
