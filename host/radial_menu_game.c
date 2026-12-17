/* (Triforce) The radial menus' side in the game (radial_menu_game.h), Ocarina of Time 1.1.1, for the renderer's radial menus
   (gpu/vk/radial_menu.cpp, through its table: rx_radial_menu).

   The game's item bar is its sequence's ShortCut.module: L or R held in play pauses the game and opens the bar's screens,
   their release closes them. With the radial menus on, the bar's screen is never opened (hos_radial_screen, at the start of the
   sequence's open-screen and close-screen nodes: nx2/oot_patches.py patch_radial_screens; its background, the paused game's
   blurred picture, still is): the game decides when the bar
   would show, and a radial menu shows instead for as long as it would have, the D-pad's for L and the items' for R (the last
   of the two pressed). The pause stays the game's own. An item radial menu's slot is equipped (its era's AssignableItem
   enum) a few reads after the release, once the game's sequence closed the bar.

   What runs where:
   - the pad read (hos_radial_pad_read, nn_hid.c npad_states) decides: a radial menu opened, a slot picked, a D-pad or C button
     press. It reads the game (gpu/vk/oot_game_data.h: inside the heap and the image alone, never faulting) and changes
     nothing of it.
   - what is to change in the game is queued (acts) and made at Link's next update (hos_radial_player, from hos_main.c under
     the debug tools' lock): through the game's own setters, on the same thread and lock as the Inventory page's pouch edits.
   - the HUD's D-pad icons are reset on the HUD screen's own update (hos_radial_screen_tick), or inside the animation calls
     the game makes for them (hos_radial_dpad_icon); the pause menu's focus is told by host/oot_menu.c (hos_radial_menu_focus). */
#include "radial_menu_game.h"
#include "oot_game.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "../gpu/vk/oot_game_data.h"
#include "../gpu/vk/vk_api.h"

int rx_option(int id, int otherwise);
int hos_ini_option(const char *key, int otherwise);
int vr_session_on(void);
/* ((Triforce VR) Full Gesture: a direction's item put on ZR, not used (a favourites bar): the hands' gesture uses it */
static int fg_dpad_assign_only(void) {
    int vr_simplified_sprint(void);
    return vr_session_on() && !vr_simplified_sprint();
}
/* ((Triforce) the R Stick Mode row: 1 C buttons (the right stick's left, right and down, items put and used as the D-pad's) */
static int rstick_c(void) {   /* (never in a headset's session) */
    static int file = -1;
    int vr_session_on(void);
    if (file < 0) file = hos_ini_option("rstick_mode", 0);
    return rx_option(HOS_OPT_RSTICK_MODE, file) == 1 && !vr_session_on();
}
int hos_rstick_c(void) { return rstick_c(); }   /* (host/oot_shield_button.c too) */
/* ((Triforce) the Dpad row's Assignable+Navi: up Navi's, the game's own Navi moved there (host/oot_shield_button.c) */
int hos_dpad_navi(void) {
    static int file = -1;
    if (file < 0) file = hos_ini_option("dpad", 0);
    return rx_option(HOS_OPT_DPAD, file) == 3;
}
/* ((Triforce) the game's own Navi (its D-pad's right) kept, moved where she shows: C-up, or the Assignable+Navi D-pad's up */
static int navi_kept(void) { return rstick_c() || hos_dpad_navi(); }
/* ((Triforce) the Dpad row's Off: no D-pad in play, neither the game's nor the Assignable one, none drawn, none pressed (a VR
   hand's gestures still the game's own) */
int hos_dpad_off(void) {
    static int file = -1;
    if (file < 0) file = hos_ini_option("dpad", 0);
    return rx_option(HOS_OPT_DPAD, file) == 1;
}

const MkwVkRadialMenu *rx_radial_menu(void);   /* (rx_backend.c) */
int hos_input_movie_active(void);              /* (input_movie.c) */
int64_t hos_oot_player_seen_ns(void);           /* (hos_main.c: when Link's update last ran, 0 never) */

static OotDataMem mem_now(void) { return oot_data_host_mem(); }
static uint64_t rd_ptr(const OotDataMem *m, uint64_t a) { return oot_data_ptr(m, a); }

int oot_event_playing(void) {
    const OotDataMem m = mem_now();
    return oot_data_event(&m);
}

int oot_childhood(void) {
    const OotDataMem m = mem_now();
    int child = 1;
    oot_data_flag(&m, "Sequence_IsChildhood", &child);
    return child;
}

int oot_paused(void) {
    const OotDataMem m = mem_now();
    return oot_data_paused(&m);
}

/* (f_80400980: manager, the value's hash, the name's hash) */
void oot_enum_set(Ctx *c, const char *name, const char *value) {
    A64Fn set = a64_lookup(0x80400980ULL);
    const OotDataMem m = mem_now();
    const uint64_t mgr = oot_data_gdm(&m);
    if (!set || !mgr) return;
    const Ctx saved = *c;
    c->x[31] = (c->x[31] - 0x100) & ~0xfULL;
    c->x[0] = mgr, c->x[1] = oot_data_hash(value), c->x[2] = oot_data_hash(name);
    set(c);
    *c = saved;
}

/* a text member of a game data struct set through the game's own setter (f_80464840: manager, the value's char * (its
   address), the struct's handle {its descriptor: the struct entry (kind 32) of its name; 0; flags 0}, the member's name's
   hash), which queues it for the manager's next update as the Equipment page's does. The handle, the char * and the text
   go below the stack */
static void oot_text_member_set(Ctx *c, const OotDataMem *m, const char *strct, const char *member, const char *value) {
    A64Fn set = a64_lookup(0x80464840ULL);
    const uint64_t mgr = oot_data_gdm(m), desc = oot_data_entry(m, 32, 0x20, oot_data_hash(strct));
    const size_t n = strlen(value) + 1;
    if (!set || !mgr || !desc || n > 64) return;
    const Ctx saved = *c;
    c->x[31] = (c->x[31] - 0x100) & ~0xfULL;
    const uint64_t handle = c->x[31] + 0x80, ptr = handle + 0x10, text = ptr + 0x10;
    recomp_store64(c, handle, desc), recomp_store64(c, handle + 8, 0);
    for (size_t i = 0; i < n; i++) recomp_store8(c, text + i, (uint8_t)value[i]);
    recomp_store64(c, ptr, text);
    c->x[0] = mgr, c->x[1] = ptr, c->x[2] = handle, c->x[3] = oot_data_hash(member);
    set(c);
    *c = saved;
}

/* Link's equipment is the pouch's: PlayerStatus is its copy in the game data. The pouch takes the copy's equipment again
   through f_80f401b0 (the pouch, 0), what the sequence's SeqOneShotPouchTargetSyncEquipmentIndex does after a save's load
   (the pouch at [[main 0x84c9e0d0]]); Link then makes the equipment's actors. sync_until: told once the game data manager's
   update has taken the change (its member's value read again at each of Link's updates) or a second on; 0 none due */
static int64_t sync_until;
static char sync_key[48], sync_value[64];

static void pouch_take_equipment(Ctx *c, const OotDataMem *m) {
    A64Fn sync = a64_lookup(0x80f401b0ULL);
    const uint64_t slot = rd_ptr(m, 0x84c9e0d0ULL), pouch = slot ? rd_ptr(m, slot) : 0;
    if (!sync || !pouch) return;
    const Ctx saved = *c;
    c->x[31] = (c->x[31] - 0x100) & ~0xfULL;
    c->x[0] = pouch, c->x[1] = 0;
    sync(c);
    *c = saved;
}

/* the boots and the head's piece (a mask, the Lens of Truth) are worn by a flag of the game data beside their PlayerStatus
   member, which keeps the piece while it is off (the game's own D-pad down and up set and clear it: its press puts the
   member's piece on). Their names are not in the game's files: the game data list's hashes. Set through the game's own
   setter for a Bool (f_806a2b20: the manager, the value, the hash), as host/hos_main.c oot_gd_set does */
#define WORN_BOOT 0xa6719419u
#define WORN_HEAD 0xc27c80fbu
#define AGONY_EQUIP 0x58bda396u    /* (PlayerStatus.IsEquipAgonyStone: set when the stone is got) */
#define AGONY_ACTIVE 0x71426924u   /* (PlayerStatus.IsActiveAgonyStone: on or off) */
#define AGONY_MEMBER "IsActiveAgonyStone"   /* (radial_menu.cpp kGear's member for the Stone of Agony: agony_switch) */
static int worn_flag(const OotDataMem *m, uint32_t hash) {
    int on = 0;
    return oot_data_flag_hash(m, hash, &on) && on;
}
static void worn_set(Ctx *c, const OotDataMem *m, uint32_t hash, int on) {
    A64Fn set = a64_lookup(0x806a2b20ULL);
    const uint64_t mgr = oot_data_gdm(m);
    if (!set || !mgr) return;
    const Ctx saved = *c;
    c->x[31] = (c->x[31] - 0x100) & ~0xfULL;
    c->x[0] = mgr, c->x[1] = (uint64_t)(on != 0), c->x[2] = hash;
    set(c);
    *c = saved;
}

/* a gear on the D-pad put on (radial_menu.h radial_menu_dpad_gear): the boots, a mask or the Lens of Truth already on are
   taken off (their flag cleared, the piece kept, as the game's own D-pad does) */
static void agony_switch(Ctx *c, const OotDataMem *m);
static void gear_put_on(Ctx *c, const OotDataMem *m, const char *member, const char *gear) {
    if (!strcmp(member, AGONY_MEMBER)) {   /* (the Stone of Agony: switched, not put on) */
        agony_switch(c, m);
        return;
    }
    char key[48], now[64] = "";
    snprintf(key, sizeof key, "PlayerStatus.%s", member);
    oot_data_text(m, key, now);
    const uint32_t worn = !strcmp(member, "EquipBoot") ? WORN_BOOT : !strcmp(member, "EquipHeadArmor") ? WORN_HEAD : 0;
    const int on = !strcmp(now, gear) && (!worn || worn_flag(m, worn));
    if (on && !worn) return;
    if (!on) oot_text_member_set(c, m, "PlayerStatus", member, gear);
    if (worn) worn_set(c, m, worn, !on);
    snprintf(sync_key, sizeof sync_key, "%s", key), snprintf(sync_value, sizeof sync_value, "%s", gear);
    sync_until = hos_now_ns() + 1000000000LL;
}

/* ((Triforce) The Stone of Agony (the Echo Gem in some of the game's text), from the N64 item menu's Equipment page or a D-pad
   direction (radial_menu.cpp kGear: its member AGONY_MEMBER), switched as the game's own Equipment page switches it (its A on
   the stone's pane, f_833da470 +0x330): PlayerStatus.IsActiveAgonyStone read, then f_833c77f0 (the pouch, the state wanted, the
   address of a pointer to its name). On: the pouch equips it (f_80a9acd0, mode 3: IsEquipAgonyStone and IsActiveAgonyStone
   set, as when it is got); off: it unequips it (f_833c6a40: IsActiveAgonyStone cleared, IsEquipAgonyStone kept). Link reads
   both (f_80a98d40), and so does the menu's cell (radial_menu.cpp agony_on): switched from what it shows. The name and its
   pointer go below the stack */
static void agony_switch(Ctx *c, const OotDataMem *m) {
    A64Fn set = a64_lookup(0x833c77f0ULL);
    const uint64_t slot = rd_ptr(m, 0x84c9e0d0ULL), pouch = slot ? rd_ptr(m, slot) : 0;
    if (!set || !pouch) return;
    static const char name[] = "Item_AgonyStone";
    const int on = !(worn_flag(m, AGONY_EQUIP) && worn_flag(m, AGONY_ACTIVE));
    const Ctx saved = *c;
    c->x[31] = (c->x[31] - 0x100) & ~0xfULL;
    const uint64_t ref = c->x[31] + 0x80, text = ref + 0x10;
    for (size_t i = 0; i < sizeof name; i++) recomp_store8(c, text + i, (uint8_t)name[i]);
    recomp_store64(c, ref, text);
    c->x[0] = pouch, c->x[1] = (uint64_t)on, c->x[2] = ref;
    set(c);
    *c = saved;
}

/* ---- what the pad read asks of the game, made at Link's next update (hos_radial_player) */

enum { ACT_ASSIGN = 1, ACT_GEAR };
typedef struct {
    int kind;
    uint32_t ticket;
    char member[24], value[48];   /* (ACT_ASSIGN: the AssignableItem value; ACT_GEAR: its PlayerStatus member and the gear) */
} Act;
static SRWLOCK act_lock = SRWLOCK_INIT;
static Act acts[4];
static int act_n;
static uint32_t act_queued;            /* (the last ticket given: the pad read's alone) */
static volatile uint32_t act_taken;    /* (the last ticket made: hos_radial_player) */

/* (the pad read) an act for the game; its ticket, 0 when none is free (four already wait) */
static uint32_t act_put(int kind, const char *member, const char *value) {
    uint32_t ticket = 0;
    AcquireSRWLockExclusive(&act_lock);
    if (act_n < 4) {
        Act *a = &acts[act_n++];
        memset(a, 0, sizeof *a);
        if (++act_queued == 0) ++act_queued;   /* (0 is none) */
        a->kind = kind, a->ticket = ticket = act_queued;
        snprintf(a->member, sizeof a->member, "%s", member ? member : "");
        snprintf(a->value, sizeof a->value, "%s", value ? value : "");
    }
    ReleaseSRWLockExclusive(&act_lock);
    return ticket;
}
static int act_done(uint32_t ticket) { return (int32_t)(__atomic_load_n(&act_taken, __ATOMIC_ACQUIRE) - ticket) >= 0; }

/* (Link's update, hos_main.c; or, while it does not run (a pause: the N64 item menu's, the pause menu's), a screen's update on the
   game's thread, hos_radial_screen_tick: the Equipment page shows a gear put on at once. Never two at a time: run_lock) */
static void radial_run(Ctx *c);
void hos_radial_player(Ctx *c) {
    static SRWLOCK run_lock = SRWLOCK_INIT;
    if (!TryAcquireSRWLockExclusive(&run_lock)) return;
    radial_run(c);
    ReleaseSRWLockExclusive(&run_lock);
}
static void radial_run(Ctx *c) {
    Act got[4];
    int n = 0;
    if (__atomic_load_n(&act_n, __ATOMIC_RELAXED) || sync_until) {
        AcquireSRWLockExclusive(&act_lock);
        n = act_n;
        memcpy(got, acts, sizeof acts);
        act_n = 0;
        ReleaseSRWLockExclusive(&act_lock);
    }
    if (!n && !sync_until) return;
    const OotDataMem m = mem_now();
    for (int i = 0; i < n; i++) {
        if (got[i].kind == ACT_ASSIGN) {
            int child = 1;
            oot_data_flag(&m, "Sequence_IsChildhood", &child);
            oot_enum_set(c, child ? "PlayerStatus.AssignableItem.Child" : "PlayerStatus.AssignableItem.Adult", got[i].value);
        } else if (got[i].kind == ACT_GEAR)
            gear_put_on(c, &m, got[i].member, got[i].value);
        __atomic_store_n(&act_taken, got[i].ticket, __ATOMIC_RELEASE);
    }
    if (sync_until) {   /* (once the change is in the game data, or a second on) */
        char now[64] = "";
        oot_data_text(&m, sync_key, now);
        if (!strcmp(now, sync_value) || hos_now_ns() >= sync_until) sync_until = 0, pouch_take_equipment(c, &m);
    }
}

/* the sequence's item bar: its screen opened (hos_radial_screen) and not closed since; the radial menu its L or R asked for
   (the last of the two pressed: 1 the D-pad's, 2 the items') */
static volatile int bar_open;
static int last_kind = 2;

int hos_radial_screen(Ctx *c, int open) {
    const MkwVkRadialMenu *w = rx_radial_menu();
    if (!w || !w->enabled()) return 0;
    const OotDataMem m = mem_now();
    const uint64_t node = c->x[0], param = rd_ptr(&m, node + 32) & ~3ULL, text = param ? rd_ptr(&m, param) : 0;
    char name[16] = "";
    if (!text || !oot_data_rd(&m, text, name, sizeof name - 1)) return 0;
    name[sizeof name - 1] = 0;
    if (strcmp(name, "ShortCut_00")) return 0;   /* (its background, ShortCutBG_00, opens: the paused game's blurred picture) */
    __atomic_store_n(&bar_open, open, __ATOMIC_RELEASE);
    const uint32_t v = recomp_load32(c, node + 24);   /* (done, as the node marks itself: the top bit, its count kept) */
    recomp_store32(c, node + 24, 0x80000000u | (v & 0x3fffffffu));
    return 1;
}

/* the HUD's D-pad (its controller, handed over at its setup f_833dad80): its icons' animations, IsOcarinaVisible (+48),
   IsHeadVisible (+64), IsBootVisible (+72), IsNaviIconVisible (+88), kept at their start (off) while the radial menus are on:
   the D-pad's items show around it instead (radial_menu.h) */
static volatile uint64_t dpad_hud;

void hos_radial_dpad_hud(uint64_t hud) { __atomic_store_n(&dpad_hud, hud, __ATOMIC_RELEASE); }

/* the D-pad's own picture, the button font's D-pad in its text pane T_ShortCutUD_00, found through the layout's find-pane-by-
   name (f_8045e1e0: the layout, the D-pad's +32; the name), hidden while the radial menus are on: bit 0 of the pane's flags
   (+168) is its visibility, as the game's own hiding of a layout's root shows */
static void dpad_glyph(Ctx *c, const OotDataMem *m, uint64_t hud, int hide) {
    static const char name[] = "T_ShortCutUD_00";
    static uint64_t for_hud, pane;
    static int hidden;
    if (for_hud != hud) {
        for_hud = hud, pane = 0, hidden = 0;
        A64Fn find = a64_lookup(0x8045e1e0ULL);
        const uint64_t layout = rd_ptr(m, hud + 32);
        if (!find || !layout) return;
        const Ctx saved = *c;
        c->x[31] = (c->x[31] - 0x100) & ~0xfULL;
        const uint64_t at = c->x[31] + 0x80;
        for (size_t i = 0; i < sizeof name; i++) recomp_store8(c, at + i, (uint8_t)name[i]);
        c->x[0] = layout, c->x[1] = at;
        find(c);
        pane = c->x[0];
        *c = saved;
        if (pane && !oot_data_rd(m, pane + 168, &(uint32_t){0}, 4)) pane = 0;
        hos_log("radial menus: the HUD D-pad's picture, pane %#llx", (unsigned long long)pane);
    }
    if (!pane || hide == hidden) return;
    const uint32_t flags = recomp_load32(c, pane + 168);
    recomp_store32(c, pane + 168, hide ? flags & ~1u : flags | 1u);
    hidden = hide;
}

static const int dpad_icon_at[4] = {48, 64, 72, 88};

/* the Assignable D-Pad turned on while the HUD's own D-pad icons already show: each icon's animation put at its start (f_802f0fe0,
   as hos_radial_dpad_icon does to their next show), which leaves the icon off; the game shows them again itself when it is
   turned off (their next show) */
static void dpad_icons_off(Ctx *c, const OotDataMem *m, uint64_t hud) {
    A64Fn reset = a64_lookup(0x802f0fe0ULL);
    if (!hud || !reset) return;
    for (int i = 0; i < 4; i++) {
        if (dpad_icon_at[i] == 88 && navi_kept()) continue;   /* (Navi's, the game's right: kept, moved to C-up or the D-pad's up) */
        const uint64_t anim = rd_ptr(m, hud + dpad_icon_at[i]);
        if (!anim) continue;
        const Ctx saved = *c;
        c->x[31] = (c->x[31] - 0x100) & ~0xfULL;
        c->x[0] = anim;
        reset(c);
        *c = saved;
    }
}

int hos_radial_dpad_icon(Ctx *c, uint64_t anim) {
    static const int *const at = dpad_icon_at;
    const uint64_t hud = __atomic_load_n(&dpad_hud, __ATOMIC_ACQUIRE);
    if (!hud || !anim) return 0;
    const OotDataMem m = mem_now();
    int mine = 0;
    for (int i = 0; i < 4 && !mine; i++) mine = !(at[i] == 88 && navi_kept()) && rd_ptr(&m, hud + at[i]) == anim;   /* (Navi's kept) */
    if (!mine) return 0;
    const MkwVkRadialMenu *w = rx_radial_menu();
    const int on = w && w->dpad_mode();   /* (with an Assignable D-Pad: the game's own D-pad otherwise) */
    dpad_glyph(c, &m, hud, on);
    return on;
}

/* the HUD's screen: the one whose +816 is the D-pad's controller (its setup, f_83415d20, makes the controller, keeps it there
   and hands it to f_833dad80). On its update (host/oot_menu.c) the icons go off when the Assignable D-Pad comes on, and its
   picture shows again when it goes off */
void hos_radial_screen_tick(Ctx *c, uint64_t screen) {
    {   /* (Link's update not running: what is queued made here, on the game's thread) */
        const int64_t seen = hos_oot_player_seen_ns();
        if (!seen || hos_now_ns() - seen > 100000000LL) hos_radial_player(c);
    }
    const uint64_t hud = __atomic_load_n(&dpad_hud, __ATOMIC_ACQUIRE);
    if (!hud || !screen) return;
    const OotDataMem m = mem_now();
    if (rd_ptr(&m, screen + 816) != hud) return;
    const MkwVkRadialMenu *w = rx_radial_menu();
    const int mode = w && w->dpad_mode();
    static uint64_t for_hud;
    static int mode_was;
    if (for_hud == hud && mode == mode_was) return;
    if (mode) dpad_icons_off(c, &m, hud);
    dpad_glyph(c, &m, hud, mode);
    for_hud = hud, mode_was = mode;
}

/* the pause menu's page (0 Collection, 1 Equipment, 2 Items, 3 System; -1 none seen) and its focused pane, as its focus
   handler f_802ed660 (screen, pane) sees them: the pane's page object (+32, or through +32 then +48 for a pane in a part:
   flag 0x20 of +65), named at +128 -> +248 -> +24 */
static volatile int menu_page = -1;
static volatile uint64_t menu_pane, menu_screen;


static const char *guest_text(const OotDataMem *m, uint64_t a, char *buf, size_t cap) {
    buf[0] = 0;
    if (!a || !oot_data_rd(m, a, buf, cap - 1)) return buf;
    buf[cap - 1] = 0;
    for (size_t i = 0; buf[i]; i++)
        if ((unsigned char)buf[i] < 32 || (unsigned char)buf[i] > 126) return buf[i] = 0, buf;
    return buf;
}

/* the item or gear's name of the slot that holds the pane on the Items page (the pause menu's screen +776: its slots'
   count +112, list +120; a slot's pane +232, its item's name +144) or the Equipment page (+784: +72, +80; +216, +136) */
static const char *page_slot_name(const OotDataMem *m, int at, int count, int list, int pane_at, int name_at, char *buf, size_t cap) {
    const uint64_t screen = __atomic_load_n(&menu_screen, __ATOMIC_ACQUIRE), pane = __atomic_load_n(&menu_pane, __ATOMIC_ACQUIRE);
    const uint64_t pg = screen ? rd_ptr(m, screen + at) : 0, arr = pg ? rd_ptr(m, pg + list) : 0;
    int32_t n = 0;
    buf[0] = 0;
    if (!arr || !oot_data_rd(m, pg + count, &n, 4) || n <= 0 || n > 200) return NULL;
    int bottles = 0;   /* (the Items page's bottles are Item_Bottle, or named by what they hold: the first in its list is bottle A...) */
    for (int i = 0; i < n; i++) {
        const uint64_t slot = rd_ptr(m, arr + 8ull * i);
        char name[32];
        const int bottle = slot && !strncmp(guest_text(m, rd_ptr(m, slot + name_at), name, sizeof name), "Item_Bottle", 11);
        if (slot && rd_ptr(m, slot + pane_at) == pane) {
            if (bottle && bottles < 5) return snprintf(buf, cap, "Bottle%c", 'A' + bottles), buf;
            return guest_text(m, rd_ptr(m, slot + name_at), buf, cap)[0] ? buf : NULL;
        }
        bottles += bottle;
    }
    return NULL;
}

/* the slot's item under the cursor on the Items page (2), the Equipment page (1) or the Collection page (0: +792, two lists,
   the upgrades' (+72, +80) and the ocarinas' (+88, +96); a slot's pane +200, its name +120) */
static const char *menu_slot_name(const OotDataMem *m, int page, char *buf, size_t cap) {
    if (page == 2) return page_slot_name(m, 776, 112, 120, 232, 144, buf, cap);
    if (page == 1) return page_slot_name(m, 784, 72, 80, 216, 136, buf, cap);
    if (page == 0 && page_slot_name(m, 792, 88, 96, 200, 120, buf, cap)) return buf;
    return page == 0 ? page_slot_name(m, 792, 72, 80, 200, 120, buf, cap) : NULL;
}

/* the middle of a pause menu button's picture, in the layout's units (3840 x 2160, from the screen's middle, y up), as
   host/oot_menu.c button_rect reads its boxes: the hit box's middle (+0x58: its global matrix at +0x28, scale m[0], m[4],
   translation m[9], m[10]; its rectangle at +0x84), or the second box's translation (+0xfc, +0x100) when that box is shown
   (its scale, +0xd8) and near the hit box (a hit box over a side of its picture). The Items page keeps the other age's
   pictures away from their slots (off the screen): the hit box then. 1 when it has one */
static int button_middle(const OotDataMem *mem, uint64_t button, float *x, float *y) {
    float m[12], b[4], c[2], s2 = 0;
    const uint64_t box = button ? rd_ptr(mem, button + 0x58) : 0;
    if (!box || !oot_data_rd(mem, box + 0x28, m, sizeof m) || !oot_data_rd(mem, box + 0x84, b, sizeof b)) return 0;
    if (!(m[0] > 1e-3f) || !(m[4] > 1e-3f)) return 0;
    const float w = m[0] * b[2], h = m[4] * b[3];
    *x = m[9] + m[0] * b[0] + w * 0.5f, *y = m[10] + m[4] * b[1] + h * 0.5f;
    if (oot_data_rd(mem, box + 0xd8, &s2, 4) && s2 > 1e-3f && oot_data_rd(mem, box + 0xfc, c, sizeof c) &&
        c[0] - *x < w && *x - c[0] < w && c[1] - *y < h && *y - c[1] < h)
        *x = c[0], *y = c[1];
    return 1;
}

void hos_radial_menu_focus(uint64_t screen, uint64_t pane) {
    static const char *const pages[] = {"PaCollectMenu_00", "PaEquipmentMenu_00", "PaItemMenu_00", "PaSystemMenu_00"};
    const OotDataMem m = mem_now();
    uint8_t flags = 0;
    if (!pane || !oot_data_rd(&m, pane + 65, &flags, 1)) return;
    const uint64_t part = (flags & 0x20) ? rd_ptr(&m, pane + 32) : 0;
    const uint64_t at = (flags & 0x20) ? (part ? part + 48 : 0) : pane + 32, obj = at ? rd_ptr(&m, at) : 0;
    char page[64];
    guest_text(&m, obj ? rd_ptr(&m, rd_ptr(&m, rd_ptr(&m, obj + 128) + 248) + 24) : 0, page, sizeof page);
    int p = -1;
    for (int i = 0; i < 4; i++)
        if (!strcmp(page, pages[i])) p = i;
    __atomic_store_n(&menu_page, p, __ATOMIC_RELEASE), __atomic_store_n(&menu_pane, pane, __ATOMIC_RELEASE);
    __atomic_store_n(&menu_screen, screen, __ATOMIC_RELEASE);
}

/* a press of the game's own D-pad made for it (an ocarina played, Navi called): its bit and the reads it is held for, once the
   game's sequence has closed the bar and the game runs again (a press while it closes is the bar's); the game's pad: Up 13,
   Right 14 (Navi), Down 15, Left 12 (the ocarina) */
static int game_dpad_bit = -1, game_dpad_reads;

/* a value from a radial menu or the D-pad used: an ocarina played (the game's D-pad left), a gear worn (or taken off: the
   boots, a mask, the Lens), the rest put on the game's own item button, ZR (its AssignableItem, at Link's next update). The
   ticket of that last one, 0 for the others */
static uint32_t use_value(const MkwVkRadialMenu *w, const char *value) {
    if (!value) return 0;
    if (!strncmp(value, "Item_Ocarina_", 13)) return game_dpad_bit = 12, game_dpad_reads = 0, 0;
    const char *member = w->gear_member(value);
    if (member) return act_put(ACT_GEAR, member, value), 0;
    return act_put(ACT_ASSIGN, NULL, value);
}

/* ((Triforce) the R Stick Mode C buttons' first person (below), on; and an item that aims (a C button's or the D-pad's, used
   from it: first person ends and it is used, so its own aim takes over) */
static int flat_fp;
static int aims_value(const char *v) {
    static const char *const ranged[] = {"SlingShot", "Bow", "FireArrow", "IceArrow", "LightArrow", "Boomerang", "Hookshot", "Longshot"};
    for (size_t i = 0; v && i < sizeof ranged / sizeof *ranged; i++)
        if (!strcmp(v, ranged[i])) return 1;
    return 0;
}
/* ((Triforce) the Projectile Aim Style row's First person: a projectile used from a C button or the D-pad (not the boomerang,
   the game's view) keeps first person once its aim ends (fp_hold), as the N64's: another projectile used from there stays
   in it, any other action or ZL ends it; ZL let go with the projectile still held has it again) */
static int fp_hold;
static int dpad_proj;   /* (a projectile used from the D-pad, its direction still held) */
static int fp_aim_row(void) {
    static int file = -1;
    if (file < 0) file = hos_ini_option("aim_view", 1);
    return rx_option(HOS_OPT_AIM_VIEW, file) == 1;
}
static int aims_fp(const char *v) { return aims_value(v) && strcmp(v, "Boomerang") && fp_aim_row(); }

/* ((Triforce) host/nn_fs.c, each file the game opens: a save's progress ("save:/slot_NN/progress.sav") read is that save loaded,
   written that save made: the radial menus keep each save's D-pad and C buttons (radial_menu.cpp radial_menu_save_slot) */
void hos_radial_save_slot(const char *guest, int writing) {
    const char *p = guest ? strstr(guest, "slot_") : NULL;
    if (!p || p[5] < '0' || p[5] > '9' || p[6] < '0' || p[6] > '9' || strcmp(p + 7, "/progress.sav")) return;
    const MkwVkRadialMenu *w = rx_radial_menu();
    if (!w) return;
    if (w->save_dir) {   /* (the slot's own folder: its C buttons kept beside its progress.sav) */
        int hos_fs_save_root(char *out, size_t cap);   /* (host/nn_fs.c) */
        char root[1024];
        if (hos_fs_save_root(root, sizeof root)) {
            char dir[1100];
            snprintf(dir, sizeof dir, "%s\\slot_%c%c", root, p[5], p[6]);
#ifndef _WIN32
            for (char *q = dir; *q; q++)   /* (nn_fs.c writes Windows separators) */
                if (*q == '\\') *q = '/';
#endif
            w->save_dir(dir);
        }
    }
    hos_log("radial: save slot %c%c's progress %s: its button assignments %s", p[5], p[6], writing ? "written" : "read",
            writing ? "written into its folder" : "taken from its folder");
    if (w->save_slot) w->save_slot((p[5] - '0') * 10 + (p[6] - '0'), writing);
}

/* ((Triforce) the game's item bar (the R button's carousel, Item menu overlay's Item Bar): its middle item as host/oot_menu.c
   bar_item finds it each frame the carousel runs, and where its picture is (the layout's units) */
int64_t hos_now_ns(void);
static SRWLOCK bar_lock = SRWLOCK_INIT;
static char bar_name[48];
static float bar_x, bar_y;
static volatile int64_t bar_at;
void hos_radial_bar_item(const char *name, float x, float y) {
    AcquireSRWLockExclusive(&bar_lock);
    snprintf(bar_name, sizeof bar_name, "%s", name);
    bar_x = x, bar_y = y;
    ReleaseSRWLockExclusive(&bar_lock);
    __atomic_store_n(&bar_at, hos_now_ns(), __ATOMIC_RELEASE);
}
static int bar_shown(void) {
    const int64_t at = __atomic_load_n(&bar_at, __ATOMIC_ACQUIRE);
    return at && hos_now_ns() - at < 150000000LL;
}
static void bar_put(const MkwVkRadialMenu *w, int dir) {
    char name[48];
    float x, y;
    AcquireSRWLockExclusive(&bar_lock);
    snprintf(name, sizeof name, "%s", bar_name), x = bar_x, y = bar_y;
    ReleaseSRWLockExclusive(&bar_lock);
    if (name[0]) w->dpad_put_item(dir, name, 1, x, y);
}
void hos_radial_bar_pad(uint64_t *buttons, int32_t stick[4]) {
    static uint64_t was;
    static int flicked;
    const uint64_t pressed = *buttons & ~was;
    was = *buttons;
    const MkwVkRadialMenu *w = rx_radial_menu();
    if (!w || hos_input_movie_active() || !bar_shown()) {
        flicked = 0;
        return;
    }
    if (w->dpad_mode()) {   /* (the D-pad's directions: the carousel turned by the left stick alone meanwhile) */
        static const int bits[4] = {13, 14, 15, 12};
        for (int d = 0; d < 4; d++)
            if (pressed >> bits[d] & 1) bar_put(w, d);
        *buttons &= ~(0xfull << 12);
    }
    if (rstick_c()) {   /* (a flick of the right stick left, right or down: C-left, C-right, C-down) */
        const double sx = stick[2] / 32767.0, sy = stick[3] / 32767.0, m = sx * sx + sy * sy;
        if (m < 0.3 * 0.3) flicked = 0;
        else if (!flicked && m > 0.7 * 0.7) {
            flicked = 1;
            const int d = fabs(sx) > fabs(sy) ? (sx < 0 ? 4 : 5) : (sy < 0 ? 6 : -1);
            if (d >= 0) bar_put(w, d);
        }
        stick[2] = stick[3] = 0;
    }
}

void hos_radial_pad_read(Ctx *c, uint64_t *buttons, int32_t stick[4]) {
    (void)c;
    const MkwVkRadialMenu *w = rx_radial_menu();
    if (!w) return;
    if (hos_input_movie_active()) {   /* (an input recording: the pad as it is; the radial menus' changes are not presses it keeps) */
        w->menu_page(-1);
        return;
    }
    const OotDataMem mem = mem_now();
    {
        const int64_t seen = hos_oot_player_seen_ns();
        const int updating = seen && hos_now_ns() - seen < 250000000LL;   /* (Link's update runs: in play, not paused) */
        w->game_state(mem.heap_lo, mem.heap_hi, mem.image_lo, mem.image_hi, updating);
    }
    const int mode = w->dpad_mode();   /* (the Assignable D-Pad: 0 the game's own, 1 three slots and Navi, 2 four slots) */
    const int paused = oot_data_paused(&mem), player = oot_data_player(&mem) != 0;
    if (hos_dpad_off() && player && !paused) {   /* (Dpad Off: the directions kept from the game in play, but the hand
                                                    controllers' gestures' own, a mask's) */
        uint64_t vr_pad_dpad(void);
        *buttons &= ~(0xfull << 12 & ~vr_pad_dpad());
    }
    static uint64_t was;
    static int idle;   /* (reads with neither L nor R held while the bar is taken as open: a close the sequence never made) */
    static int menu_up;   /* (a menu open at the last read: the N64 item menu holds the bar's shoulder for the game itself) */
    const uint64_t pressed = *buttons & ~was;
    was = *buttons;
    if (pressed >> 6 & 1) last_kind = 1;
    else if (pressed >> 7 & 1) last_kind = 2;
    int open = __atomic_load_n(&bar_open, __ATOMIC_ACQUIRE);
    if (open && !menu_up && !(*buttons >> 6 & 1) && !(*buttons >> 7 & 1) && ++idle > 30) __atomic_store_n(&bar_open, 0, __ATOMIC_RELEASE), open = 0;
    if (!open) idle = 0;
    /* the pause menu's Items and Equipment pages, with an Assignable D-Pad: the D-pad's items show (radial_menu.h), and a D-pad
       press puts what the cursor is on there; the D-pad does not move the cursor meanwhile (the stick does). Its page is
       forgotten once the game runs again. ((Triforce) With R Stick Mode C Buttons the C buttons' too: a flick of the right stick
       left, right or down puts it on C-left, C-right or C-down (radial_menu.h's directions 4, 5, 6); the right stick is not
       the game's there meanwhile (no turning of the item's picture)) */
    {
        int page = __atomic_load_n(&menu_page, __ATOMIC_ACQUIRE);
        if (!paused) __atomic_store_n(&menu_page, -1, __ATOMIC_RELEASE), page = -1;
        if (page < 0 || page > 3) page = -1;
        w->menu_page(page == 0 ? 3 : page == 3 ? 4 : page);   /* ((Triforce) System 4: the N64 menu's back */
        if (page < 0 && bar_shown()) w->menu_page(5);   /* ((Triforce) the item bar: the D-pad's and C buttons' items in the HUD's places */
        if (page == 3) page = -1;
        /* ((Triforce) the N64 menu over the pause menu: the D-pad and the right stick are its own, its cursor's item put */
        if (w->n64_over_pause && w->n64_over_pause()) page = -1;
        if (page >= 0 && mode) {
            static const int bits[4] = {13, 14, 15, 12};
            for (int d = 0; d < 4; d++)
                if (pressed >> bits[d] & 1) {
                    char name[64];
                    float x, y;
                    if (menu_slot_name(&mem, page, name, sizeof name)) {
                        const int at = button_middle(&mem, __atomic_load_n(&menu_pane, __ATOMIC_ACQUIRE), &x, &y);
                        w->dpad_put_item(d, name, at, x, y);
                    }
                }
            *buttons &= ~(0xfull << 12);
        }
        if (page >= 0 && rstick_c()) {
            static int flicked;   /* (the stick out past most of its way, until back near the middle) */
            const double sx = stick[2] / 32767.0, sy = stick[3] / 32767.0, m = sx * sx + sy * sy;
            if (m < 0.3 * 0.3) flicked = 0;
            else if (!flicked && m > 0.7 * 0.7) {
                flicked = 1;
                const int d = fabs(sx) > fabs(sy) ? (sx < 0 ? 4 : 5) : (sy < 0 ? 6 : -1);   /* (up: no C button) */
                char name[64];
                float x, y;
                if (d >= 0 && menu_slot_name(&mem, page, name, sizeof name)) {
                    const int at = button_middle(&mem, __atomic_load_n(&menu_pane, __ATOMIC_ACQUIRE), &x, &y);
                    w->dpad_put_item(d, name, at, x, y);
                }
            }
            stick[2] = stick[3] = 0;
        }
    }
    /* in play, with an Assignable D-Pad, the D-pad is its items' (radial_menu.h), not the game's: a direction's press uses its
       item (use_value; one assigned to ZR: ZR (9) held while the direction is held, from 3 reads on, 9 at least). With three
       slots and Navi, up held is the game's right held (Navi) */
    static const int item_bits[4] = {13, 14, 15, 12};
    static int use_dir = -1, use_reads;
    static uint32_t use_ticket;
    static int64_t use_at;
    if (mode && !open && player && !paused && !oot_data_event(&mem)) {
        uint64_t vr_pad_dpad(void);   /* ((Triforce VR) vr_game.c: the hand controllers' gestures' D-pad, the game's own */
        const uint64_t gesture = vr_pad_dpad();
        const uint64_t mine = *buttons & ~gesture;
        const int navi = mode == 1 && (mine >> 13 & 1);
        if (use_dir < 0)
            for (int d = mode == 1 ? 1 : 0; d < 4; d++) {
                if (!((pressed & ~gesture) >> item_bits[d] & 1)) continue;
                const char *member = NULL, *item = w->dpad_equip(d), *gear = item ? NULL : w->dpad_gear(d, &member);
                fp_hold = aims_fp(item);
                if (flat_fp) {   /* (in first person: it ends; an item that aims used, nothing else; a projectile's stays in it) */
                    void oot_fp(int on);
                    flat_fp = 0;
                    if (!fp_hold) oot_fp(0);
                    if (!aims_value(item)) break;
                }
                if (gear) act_put(ACT_GEAR, member, gear);
                else if (fg_dpad_assign_only()) {   /* ((Triforce VR) Full Gesture: put on ZR alone, its use the hands' gesture */
                    if (item && strncmp(item, "Item_Ocarina_", 13) && !w->gear_member(item)) act_put(ACT_ASSIGN, NULL, item);
                } else if ((use_ticket = use_value(w, item))) use_dir = d, use_reads = 0, use_at = hos_now_ns();
                break;
            }
        const int held = use_dir >= 0 && (mine >> item_bits[use_dir] & 1);
        *buttons &= ~(0xfull << 12);
        *buttons |= gesture;
        if (navi) *buttons |= 1ull << 14;
        if (use_dir >= 0) {   /* (ZR once Link's update has put the item on it; given up a second on) */
            if (!act_done(use_ticket)) {
                if (hos_now_ns() - use_at > 1000000000LL) use_dir = -1;
            } else {
                if (++use_reads > 3 && (held || use_reads <= 9)) *buttons |= 1ull << 9;
                if (!held && use_reads > 9) use_dir = -1;
            }
        }
        dpad_proj = held && use_dir >= 0 && aims_fp(w->dpad_equip(use_dir));
    } else use_dir = -1, dpad_proj = 0;
    /* ((Triforce) R Stick Mode C Buttons, in play (the D-pad's own: no menu, conversation or cutscene; swimming and on the horse
       too), not in a VR session (its right stick turns the view): the right stick is not the game's; held left, right or down
       its C button's item is used as a D-pad direction's is (radial_menu.h's 4, 5, 6: one put on ZR, ZR held while the stick
       is, from 3 reads on, 9 at least; a gear worn, the ocarina played) */
    /* C-up: Navi (the game's D-right held while it is) while she has something to say; else first person (host/oot_first_person.c
       oot_fp: the camera at his eyes, the left stick turning the view and him with it), until any C button or A, B,
       X or Y (that press kept from the game until let go), or play stops (a menu, an event) */
    static int c_dir = -1, c_reads, c_was = -1, up_was, any_was, up_navi, stick_eat;
    static uint32_t c_ticket;
    static int64_t c_at;
    static uint64_t eat;   /* (the face buttons that ended first person: kept from the game until let go) */
    int vr_session_on(void), hos_shield_right_stick(int32_t out[2]), hos_navi_has_advice(void);
    void oot_fp(int on);
    eat &= *buttons;
    *buttons &= ~eat;
    static uint64_t raw_was;   /* (the buttons at the last read: a fresh press of any but the face buttons, ZL among them, ends
                                  first person and is the game's) */
    const uint64_t act_mask = 0x3f0ull | 0xf000ull;
    const uint64_t raw = *buttons & act_mask & ~(use_dir >= 0 ? 1ull << 9 : 0), raw_new = raw & ~raw_was;
    raw_was = raw;
    static int64_t call_off;   /* (an aim called off by C-up, since when; 0 none) */
    int oot_aim_mode(void), oot_aim_to_view(void), oot_aim_to_busy(void);
    if (rstick_c() && !open && !paused && !oot_data_event(&mem) && player && !vr_session_on()) {
        char st[48];
        oot_link_state_at(st, 0x244);
        const int scripted = !strncmp(st, "Demo", 4) || !strncmp(st, "Evt", 3);
        int hos_shield_zl_held(void);
        const int zl = (*buttons >> 8 & 1) || hos_shield_zl_held();
        /* (the hookshot caught and pulling him (HookshotStings, HookshotMove, HookshotMoveEd): first person ends) */
        const int pulled = !strncmp(st, "HookshotStings", 14) || !strncmp(st, "HookshotMove", 12);
        if (pulled) fp_hold = 0;
        if (scripted) fp_hold = 0;
        {
            /* (the player's own right stick: the shield up has the game's right stick made from the left, its aim) */
            int32_t mine[2] = {stick[2], stick[3]};
            const int guarding = hos_shield_right_stick(mine);
            const double ux = mine[0] / 32767.0, uy = mine[1] / 32767.0;
            const int any = !scripted && ux * ux + uy * uy >= 0.5 * 0.5, up = any && fabs(uy) >= fabs(ux) && uy > 0;
            const uint64_t face = *buttons & 0xfull;   /* (A, B, X, Y: the eaten ones are off already) */
            const int d_new = !any || any_was ? -1 : fabs(ux) > fabs(uy) ? (ux < 0 ? 4 : 5) : (uy < 0 ? 6 : -1);
            const int swap = d_new >= 0 && !scripted && !face && !raw_new && !zl && aims_fp(w->dpad_equip(d_new));
            if (flat_fp && swap) {   /* (a projectile's C button: that one taken out, first person kept) */
                flat_fp = 0, fp_hold = 1;
            } else if (flat_fp && (scripted || (any && !any_was) || face || raw_new || zl)) {
                flat_fp = 0, oot_fp(0), fp_hold = 0;
                eat |= face, *buttons &= ~face;
                if (any) {   /* (the C button that ended it: not its item too, unless that aims) */
                    const int d = fabs(ux) > fabs(uy) ? (ux < 0 ? 4 : 5) : (uy < 0 ? 6 : -1);
                    stick_eat = d < 0 || !aims_value(w->dpad_equip(d));
                }
            } else if (!flat_fp && up && !up_was && (fp_hold || (oot_aim_mode() && fp_aim_row()))) {
                /* (C-up with a projectile in use: first person ends, and a held aim is called off, not shot: put away (B) with
                   its button (ZR) still held, then let go; that button's direction not again until pressed anew) */
                fp_hold = 0, oot_fp(0);
                if (oot_aim_mode()) call_off = hos_now_ns();
            } else if (!flat_fp && up && !up_was) {
                up_navi = hos_navi_has_advice();
                if (!up_navi && !guarding) flat_fp = 1, fp_hold = 0, oot_fp(1);   /* (not with the shield up) */
            }
            if (!up) up_navi = 0;
            up_was = up, any_was = any;
            if (up_navi) *buttons |= 1ull << 14;
            void oot_fp_look(int32_t x, int32_t y), oot_fp_keep(int on);
            oot_fp_look(0, 0), oot_fp_keep(fp_hold);
            if (flat_fp) {   /* (Link stands; the left stick turns the view) */
                oot_fp_look(stick[0], stick[1]);
                stick[0] = stick[1] = stick[2] = stick[3] = 0;
                *buttons = 0;
                c_dir = -1, c_was = -1;
                goto c_done;
            }
        }
        /* (the Shield button's shield up: the game's right stick is its aim, made from the left stick; the player's own the
           C buttons' still) */
        int32_t own[2] = {stick[2], stick[3]};
        const int shielding = hos_shield_right_stick(own);
        /* (aiming a ranged item: standing, the left stick is the game's right (the aim, Link still); with ZL held, the left
           stick's sideways his (a strafe) and its up and down the game's right stick's (the aim's), back level when let go) */
        int oot_aim_boomerang(void), oot_view_up(double *deg);
        void oot_hold_facing(int on);
        /* (ZL before the Shield button's lock-on split takes it from the buttons: zl) */
        const int aim = !scripted && !shielding && oot_aim_mode(), zl_aim = aim && zl;
        void oot_hold_facing_now(void);
        int hos_lock_target(void);
        const int locked = zl_aim && hos_lock_target();   /* (locked on: the game aims and turns him, the stick his) */
        oot_hold_facing(zl_aim && !locked), oot_hold_facing_now();
        /* (the Aim view row's First person: aiming without ZL looks from his eyes, host/oot_first_person.c; the boomerang the game's view.
           Its up and down inverted, with ZL too: back looks up) */
        void oot_aim_fp(int on);
        const int fp_aim = aim && fp_aim_row() && !oot_aim_boomerang() && !pulled && !call_off;
        oot_aim_fp(fp_aim && !zl_aim);
        const double sx = own[0] / 32767.0, sy = own[1] / 32767.0, m = sx * sx + sy * sy;
        if (stick_eat && m < 0.5 * 0.5) stick_eat = 0;
        const int now_dir = scripted || stick_eat || m < 0.5 * 0.5 ? -1 : fabs(sx) > fabs(sy) ? (sx < 0 ? 4 : 5) : (sy < 0 ? 6 : -1);
        if (!scripted && !shielding) stick[2] = stick[3] = 0;
        static int a_was, aim_was;
        static int64_t flip_until;   /* (A with the stick back: the back the game's a moment, its backflip) */
        static int64_t still_until;  /* (the aim begun: his move let go a moment, so a walk he had stops) */
        int64_t hos_now_ns(void);
        const int a_now = (int)(*buttons & 1);
        const int64_t t = hos_now_ns();
        if (aim && !aim_was) still_until = t + 300000000;
        aim_was = aim;
        if (aim && t < still_until) stick[0] = stick[1] = 0;
        if (zl_aim && !locked) {
            double up;
            const int32_t ly = stick[1];
            if (a_now && !a_was && ly < -16384 && abs(stick[0]) < -ly) flip_until = t + 250000000;
            void oot_strafe_off(void);
            oot_strafe_off();   /* (the game strafes here itself: the ZL-alone helper's forced move test none) */
            if (t < flip_until) stick[3] = 0;
            else if (stick[1] = 0, fabs(ly / 32767.0) > 0.15) stick[3] = !fp_aim ? ly : ly == -32768 ? 32767 : -ly;
            else if (oot_view_up(&up) && fabs(up) >= 0.3) {   /* (as the VR aim's steer: full past 10 degrees, a quarter least) */
                const double push = copysign(fmax(0.25, fmin(1.0, fabs(up) / 10.0)), -up);
                stick[3] = (int32_t)(push * 32767);
            }
        } else if (aim && !zl_aim) {
            stick[2] = stick[0], stick[3] = !fp_aim ? stick[1] : stick[1] == -32768 ? 32767 : -stick[1];
            stick[0] = stick[1] = 0;
        }
        if (!zl_aim) flip_until = 0;
        a_was = a_now;
        if (now_dir >= 0 && now_dir != c_was && c_dir < 0) {   /* (a fresh push: its item) */
            const char *member = NULL, *item = w->dpad_equip(now_dir), *gear = item ? NULL : w->dpad_gear(now_dir, &member);
            fp_hold = !gear && aims_fp(item);
            if (gear) act_put(ACT_GEAR, member, gear);
            else if ((c_ticket = use_value(w, item))) c_dir = now_dir, c_reads = 0, c_at = hos_now_ns();
        }
        c_was = now_dir;
        if (c_dir >= 0) {
            const int held = now_dir == c_dir;
            if (!act_done(c_ticket)) {
                if (hos_now_ns() - c_at > 1000000000LL) c_dir = -1;
            } else {
                if (++c_reads > 3 && (held || c_reads <= 9)) *buttons |= 1ull << 9;
                if (!held && c_reads > 9) c_dir = -1;
            }
        }
        {   /* (first person kept: ended by another action or ZL, unless the projectile is still held; back once ZL is let go
               with it held. Between the item's use and its aim the view stays at his eyes; once the aim ends, first person) */
            const int proj_held = !call_off && (dpad_proj || (c_dir >= 0 && now_dir == c_dir && aims_fp(w->dpad_equip(c_dir))));
            if (raw_new && !proj_held) fp_hold = 0;
            if (zl && !proj_held) fp_hold = 0;
            if (proj_held && !zl && !pulled) fp_hold = 1;
            /* (the aim begun from first person: turned at once to where that looked (its own begins level), the view kept at his
               eyes there meanwhile, then the aim's: host/oot_first_person.c oot_aim_to_view) */
            static int aim_seen, steer;
            if (!aim || zl) aim_seen = 0, steer = 0;
            else if (!aim_seen) aim_seen = 1, steer = fp_hold && fp_aim && oot_aim_to_view();
            if (steer && !oot_aim_to_busy()) steer = 0;
            if (steer) stick[2] = stick[3] = 0, oot_aim_fp(0);
            const int gap = (fp_hold && !aim && !zl && !shielding) || steer;
            if (gap && !aim && c_dir < 0 && use_dir < 0) flat_fp = 1;
            oot_fp_keep(fp_hold), oot_fp(gap);
            if (call_off) {
                const int64_t since = t - call_off;
                if (since < 400000000) *buttons = (*buttons & ~0xfull) | 1ull << 9 | (since < 120000000 ? 2 : 0);
                else if (c_dir < 0 && use_dir < 0) call_off = 0;
                else *buttons &= ~(1ull << 9);
                if (since >= 400000000) c_dir = use_dir = -1;
            }
        }
    c_done:;
    } else {
        void oot_hold_facing(int on), oot_aim_fp(int on);
        oot_hold_facing(0), oot_aim_fp(0);
        c_dir = -1, c_was = -1, up_was = 0, any_was = 0, up_navi = 0, stick_eat = 0;
        if (flat_fp) flat_fp = 0, oot_fp(0);
        if (!open && !paused) fp_hold = 0;   /* (a menu or the pause: first person again after it) */
    }
    if (game_dpad_bit >= 0 && !open && !paused && game_dpad_reads < 8) *buttons |= 1ull << game_dpad_bit, game_dpad_reads++;
    if (game_dpad_reads >= 8) game_dpad_bit = -1, game_dpad_reads = 0;
    int vr_prompts_scheme(void);   /* ((Triforce VR) vr_game.c: the hand controllers play now, not a gamepad */
    int hos_oot_pause_front(void);   /* (host/oot_menu.c: the game's pause menu in front) */
    menu_up = w->pad(buttons, stick, stick + 2, (open ? last_kind : 0) | (vr_prompts_scheme() ? 0x100 : 0) | (hos_oot_pause_front() ? 0x200 : 0));   /* (radial_menu.h RADIAL_MENU_HANDS, RADIAL_MENU_PAUSE) */
    /* a radial menu's slot used at its close, 12 reads on (once the game's sequence has closed the bar): the gear's worn, the
       items' used */
    static int pending_kind, pending_slot = -1, pending_wait;
    int used_kind = 0, used_slot = -1;
    if (w->used(&used_kind, &used_slot)) pending_kind = used_kind, pending_slot = used_slot, pending_wait = 12;
    if (pending_slot >= 0 && --pending_wait <= 0) {
        const char *member = NULL, *gear = pending_kind == 1 ? w->gear_equip(pending_slot, &member) : NULL;
        if (gear) act_put(ACT_GEAR, member, gear);
        else if (pending_kind == 2) use_value(w, w->equip(pending_slot));
        else if (pending_kind == 3) use_value(w, w->equip(100 + pending_slot));   /* ((Triforce) the N64 item menu's cell */
        pending_slot = -1;
    }
}
