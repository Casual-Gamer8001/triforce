// The radial menus (radial_menu.cpp): the gear (L: the swords, the tunics, the shields) and the items (R), each in a fixed slot
// (clockwise from the top), shown by the game's own icons for what the save owns. Any thread (game data reads).
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { RADIAL_MENU_GEAR = 1, RADIAL_MENU_ITEMS = 2, RADIAL_MENU_ITEM_SLOTS = 16, RADIAL_MENU_GEAR_SLOTS = 9 };
// ((Triforce) the N64 item menu (the Item menu overlay row's N64): radial_menu_open's kind, its slot a cell of six by four
enum { RADIAL_MENU_N64 = 3, RADIAL_MENU_N64_COLS = 6, RADIAL_MENU_N64_ROWS = 4, RADIAL_MENU_N64_CELLS = 24 };
// (its Equipment page: radial_menu_open's slot 100 + its cell, three by four: the swords, the shields, the tunics, the Stone of
// Agony and the boots; A puts a gear on, takes boots off, switches the Stone of Agony on or off)
enum { RADIAL_MENU_N64_GEAR_COLS = 3, RADIAL_MENU_N64_GEAR = 12 };
// ((Triforce VR) with want: the hand controllers play now, not a gamepad (their grips' icons for ZL and ZR: radial_menu_hands)
enum { RADIAL_MENU_HANDS = 0x100 };
// ((Triforce) radial_menu_pad's want: the game's pause menu is in front (host/oot_menu.c hos_oot_pause_front): the N64 item
// menu opens over it
enum { RADIAL_MENU_PAUSE = 0x200 };

// A texture of the game's files: its BNTX archive in the RomFS and its name in it; gray: drawn without colour (a gear Link's
// age cannot wear, as the game's Equipment page shows it)
typedef struct {
    char file[96], tex[64];
    int gray;
} RadialMenuTex;

// What a slot shows: its icon and name, and small icons under it: the variants a tap swaps to, or the adult's arrows
// (then mini_selected frames the one in use; -1 none). Counts: the ammunition or stock left, -1 for an item without;
// maxes: how many can be carried now, -1 unknown
typedef struct {
    RadialMenuTex main;
    RadialMenuTex now;            // what is equipped from it: the variant in use (an arrow's own icon where main is the bow)
    const char *label;
    int count, max;
    RadialMenuTex mini[4];
    int mini_count[4], mini_max[4];
    int minis, mini_selected;
} RadialMenuSlot;

int radial_menu_slots(int kind);                        // the radial menu's slots
int radial_menu_slot(int kind, int slot, RadialMenuSlot *out);  // 1 when the slot holds something owned, and what it shows
int radial_menu_usable(int kind, int slot);             // owned and usable now (a gray gear is not)
int radial_menu_can_swap(int kind, int slot);           // 1 when ZL/ZR would step the slot to another owned variant
int radial_menu_tap(int kind, int slot, int dir);       // the slot's next (dir 1) or previous (-1) owned variant (kept): 1 to a later one, 2 an earlier, 0 none
// The item slot's value now, NULL when empty: an AssignableItem value, an ocarina ("Item_Ocarina_Time": played as the game's
// D-pad plays it) or a gear's name (worn: radial_menu_gear_member)
const char *radial_menu_equip(int slot);
// The gear radial menu's slot's gear wearable now (owned, at Link's age), and its PlayerStatus member; NULL when not
const char *radial_menu_gear_equip(int slot, const char **member);
// A gear's PlayerStatus member ("EquipWeapon", "EquipHeadArmor"...) by its name, NULL when the name is no gear's
const char *radial_menu_gear_member(const char *name);
int radial_menu_child(void);                            // Link is a child now (Sequence_IsChildhood)

// The radial menus' state (radial_menu.cpp), for the game's side (MkwVkRadialMenu), the overlay (vk_menu.cpp) and other inputs:
// want = the radial menu the game's side asks for at this pad read (RADIAL_MENU_GEAR, RADIAL_MENU_ITEMS: while the game's item
// bar would show, host/radial_menu_game.c; 0 none, which closes one open), with the Radial menus row on; the right stick picks
// for both (-32767..32767, y up: the left thumb stays free for the D-pad). Meanwhile the game gets the held L or R alone (its
// sequence keeps the bar open and the game paused): no stick or other button. 1 while one is open.
int radial_menu_pad(uint64_t *buttons, int32_t left[2], int32_t right[2], int want);
int radial_menu_hands(void);                  // ((Triforce VR) the last pad read's RADIAL_MENU_HANDS: the grips' icons, not ZL and ZR
int menu_radial_menus(void);                  // the Item menu overlay row is Radial Menu (vk_menu.cpp)
int menu_item_overlay(void);                  // the Item menu overlay row: 0 the game's item bar, 1 Radial Menu (vk_menu.cpp)
int menu_n64_menu(void);                      // ((Triforce) the Menu 1998 row: the N64 menu on Start (vk_menu.cpp)
int radial_menu_n64_cell(int cell, RadialMenuSlot *out);   // the N64 item menu's cell: 1 when it holds something owned, and what it shows
int radial_menu_n64_can_swap(int cell);                    // 1 when its swap would step the cell to another owned variant
int radial_menu_n64_swap_button(void);                     // the shoulders that swap while it is open: 3, L and R both; 0 shut
int radial_menu_n64_gear(int cell, RadialMenuSlot *out, int *worn);   // the Equipment page's cell: 1 owned, and whether it is worn
int radial_menu_n64_upgrade(int i, RadialMenuTex *out);
// ((Triforce) the N64 menu's Quest Status page: its cells (0 the Stone of Agony, 1 the Gerudo's Card, 2 the Gold Skulltulas' box, 3
// the heart pieces, 4-9 the songs' first row, 10-15 the warp songs, 16-21 the medallions, 22-24 the stones), each's middle and size
// in the page's units (660 x 420 from its top left, the art template's third); 1 shown (owned), with its icon, name and count
enum { RADIAL_MENU_N64_QUEST = 25 };
int radial_menu_n64_quest(int i, RadialMenuSlot *out, float rect[4], int *on);
int radial_menu_n64_quest_ghost(int i, RadialMenuTex *out);
void radial_menu_n64_staff(RadialMenuTex *out);
int radial_menu_n64_map_move_take(void);    /* ((Triforce) the Map's field: a push (0 none, else 1 up, 2 right, 3 down, 4 left) */
int radial_menu_n64_map_enter_take(void);   /* (come into it: 1 from the left tab, 2 the right; 0 not) */
void radial_menu_n64_map_exit(int side);    /* (left past its edge: 1 to the left tab, 2 the right) */
const char *radial_menu_n64_upgrade_label(int i);   // ((Triforce) the shown upgrade's name, NULL none   // its upgrades' column (0 the seeds' or arrows' bag, 1 the bombs', 2 strength, 3 the scale): 1 shown
int radial_menu_on_zr(const char *value);                  // 1 when the value is the item on ZR now (PlayerStatus.AssignableItem, Link's age's)
int radial_menu_used(int *kind, int *slot);   // a slot used at a radial menu's close (taken once): 1 with it
int radial_menu_open(int *slot);              // the radial menu open now (RADIAL_MENU_GEAR, RADIAL_MENU_ITEMS; 0 none) and its slot picked
int radial_menu_allowed(void);                // the last pad read allowed a radial menu to open
uint64_t radial_menu_closed_at(void);         // when a radial menu last closed (mkwvk::now_ns), 0 never
// Another input's radial menu (a hook: its own RadialMenuCtl): open and its slot while open (0 when closed), and a slot it used
void radial_menu_external(int open, int slot);
void radial_menu_external_used(int kind, int slot);
const struct MkwVkRadialMenu *radial_menu_table(void);
// The Assignable D-Pad row (vk_menu.cpp, with the Radial menus row on): 0 off (the game's own D-pad), 1 three slots and Navi
// (up: Navi, as the game's right), 2 four slots
int radial_menu_dpad_mode(void);
// ((Triforce VR) the Steam Frame's controllers: a second set of the D-pad's four (DPad2), X's tap swaps which is used and shown
// (vk_xr.cpp); any other pad, DPad1 always
void radial_menu_dpad_set_swap(void);
// The D-pad's items (with an Assignable D-Pad): an item slot or a gear on each D-pad direction (0 up, clockwise), put there by
// a D-pad press while a radial menu is open (on the slot the stick points at; a direction is never emptied) or on the pause
// menu's Items and Equipment pages, kept in triforce_radial_dpad.txt beside the options file. In play a direction's press uses
// it (host/radial_menu_game.c); the game's D-pad icons stay off (its HUD's Is*Visible animations) and these show around it.
// Each direction keeps an item, not a slot: the first value of its variant (the one owned best is used: Longshot before
// Hookshot, the ocarinas, the mask held), or a gear's name; on one direction alone however it was put. The child and the
// adult keep their own four (the adult's down starts with the bombs)
const char *radial_menu_dpad_equip(int dir);   // its value now (radial_menu_equip's kind), NULL when none, not owned or not Link's age's
// its icon (gray: not owned, or the other age's), and its count (-1 none) and how many can be carried; 0 when nothing owned is on it
int radial_menu_dpad_icon(int dir, RadialMenuTex *out, int *count, int *max);
int radial_menu_dpad_hud(void);                // the game's HUD shows its D-pad now (in play, nothing over it)
int radial_menu_hud_play(void);                // play as the HUD's own items show (0.5 s on, not paused, no event; vk_menu.cpp's C buttons)
const char *menu_radial_dpad_path(void);       // the file the D-pad's items are kept in (vk_menu.cpp)
const char *menu_radial_cbtn_path(void);       // ((Triforce) the file the C buttons' items are kept in (vk_menu.cpp)
int menu_rstick_c(void);
void radial_menu_navi_advice(int on);          // ((Triforce) Navi has something to say (host/radial_menu_game.c)
int radial_menu_navi_advice_now(void);         // ((Triforce) as last told: the C buttons' Navi shows only then                       // ((Triforce) the R Stick Mode row's C Buttons (vk_menu.cpp): directions 4..6 are C-left, C-right, C-down
// ((Triforce) the HUD position's moves of the HUD's sides, in the layouts' canvas units (host/oot_shield_button.c, each frame of
// play): the D-pad's (dx, dy) and the ZR item's (rx, ry); and as last told (out: those four), for the D-pad's items and the C
// buttons (vk_menu.cpp hud_map). 0 until told: the HUD's 16:9 places
void radial_menu_hud_moves(float dx, float dy, float rx, float ry);
/* the host's pad read, each time: the guest memory the game may be read from (the heap's range, the program image's), and
   whether Link's update runs */
void radial_menu_game_state(uint64_t heap_lo, uint64_t heap_hi, uint64_t image_lo, uint64_t image_hi, int link_updating);
void radial_menu_hud_moves_now(float out[4]);
// The pause menu's page shown now (host/radial_menu_game.c: 1 Equipment, 2 Items, 3 Collection; -1 none or another): on those the D-pad's
// items show (vk_menu.cpp), and a D-pad press puts the item the cursor is on (its item name, the game's: "Item_DekuStick")
void radial_menu_menu_page(int page);
int radial_menu_menu_page_now(void);
int radial_menu_menu_page_raw(void);
int radial_menu_n64_over_pause(void);
int radial_menu_n64_backdrop(void);   // ((Triforce) open over the pause menu, or shut and the pause menu still closing: the backdrop drawn
enum { RADIAL_MENU_N64_FADE_MS = 600 };   // ((Triforce) the N64 menu's fade and its side pages' slide, in and out
enum { RADIAL_MENU_N64_FLIP_MS = 450, RADIAL_MENU_N64_SETTLE_MS = 200 };   // (B's flip, its two halves; System's tabs settling between)
int64_t radial_menu_n64_fade_out_ns(void);   // ((Triforce) when its fade out began, play back after a shut (steady ns), 0 none
int radial_menu_n64_leaving(int *slot);   // (shut, still drawn until its fade out ends: RADIAL_MENU_N64 and its slot, else 0)
int radial_menu_n64_left_back(void);   // (shut from its back: the middle page not drawn as it leaves)
int64_t radial_menu_n64_sys_ns(void);   // (when the game's System page was reached after B's flip began, 0 not yet)
int radial_menu_in_play(void);   // (a save's play: no pause, menu, event or loading screen)
int64_t radial_menu_n64_back_ns(void);   // ((Triforce) when B flipped the N64 menu to its back, the game's System page (steady ns), 0 none
int radial_menu_n64_back_grab(void);   // ((Triforce) flipped, the game on its System page: the window's frames kept for the back (vk_draw.cpp)
int64_t radial_menu_start_ns(void);   // ((Triforce) when Start was last pressed with the N64 menu row (steady ns), 0 never   // ((Triforce) the N64 menu is open over the game's pause menu (its backdrop drawn under it)   // (the pause menu's page whatever the D-pad's mode: Equipment 1, Items 2, Collection 3; -1 none)
// 1 when the item is one of the radial menu's slots' or a gear's (put there); from_layout: (x, y) is where it was put from,
// in the pause menu's layout (its units: 3840 x 2160, from the middle, y up), and it flies from there to its direction
int radial_menu_dpad_put_item(int dir, const char *item, int from_layout, float x, float y);
// The last put's flight, while it lasts (1): its direction, the radial menu (RADIAL_MENU_GEAR, RADIAL_MENU_ITEMS) and slot it
// left (-1 none), or its start in the pause menu's layout (from_layout), and how far along (0..1). The direction shows its icon
// once it has landed
int radial_menu_dpad_fly(int *dir, int *radial_kind, int *radial_slot, int *from_layout, float *x, float *y, float *t);
// A put's sound due since the last call (vk_menu.cpp menu_take_sound): 1 put (HOS_MENU_SOUND_ITEM_EQUIP), 2 refused (not
// owned, the other age's, nothing there: HOS_MENU_SOUND_ITEM_ERROR), 0 none
int radial_menu_take_put_sound(void);   // 1 put, 2 refused, 3 a slot picked, 4 a slot's variants stepped
// A refused put's shake of the radial menu's slot it was put from: 1 while it lasts, *t how far along (0..1)
int radial_menu_shake(int kind, int slot, float *t);
// A ZL/ZR swap's turn of the slot's icons: 1 while it lasts, *t how far along (0..1), *id the swap's own (a new one each),
// *cw clockwise (to a later variant; to an earlier one: counter-clockwise)
int radial_menu_swap_anim(int kind, int slot, float *t, uint64_t *id, int *cw);
// A gear on the direction (from the Equipment page: a sword, a shield, a tunic, boots, the Stone of Agony): its name and its
// PlayerStatus member ("EquipWeapon"; the Stone of Agony's "IsActiveAgonyStone": switched on or off, not put on), NULL when
// none or not wearable now (not owned, or not at Link's age)
const char *radial_menu_dpad_gear(int dir, const char **member);

#ifdef __cplusplus
}

#include <cstdint>

// A radial menu's controller, the same for every input that opens the radial menus (a gamepad's L and R: radial_menu_pad): held = the buttons
// that open the radial menus (bit 0 the gear's, bit 1 the items'), sticks = each radial menu's stick (-1..1, x right, y up). A radial menu
// opens while its button is held (the first held wins) and allowed; the stick pushed past half picks the slot it points at;
// swap steps the picked slot's variants (radial_menu_tap): 1 on (ZR), -1 back (ZL); the button's release uses the slot
// the stick is held toward (an empty slot, or none, does nothing).
struct RadialMenuCtl {
    int open = 0, slot = -1;
    struct Out {
        bool closed = false;
        int used_kind = 0, used_slot = -1;
    };
    Out step(int held, bool allowed, const float sticks[2][2], uint64_t now, int swap = 0);
    void reset() { open = 0, slot = -1; }
};
#endif
