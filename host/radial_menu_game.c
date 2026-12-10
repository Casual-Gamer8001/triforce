/* (Triforce, the radial menus) The radial menus' and the Assignable D-Pad's side in the game (radial_menu_game.h), Ocarina of
   Time 1.1.1 (build e0f3ccfa, main at 0x80020000), for the renderer's radial menus (gpu/vk/radial_menu.cpp, through its table:
   rx_radial_menu). Ported from the contribution "radial menus and assignable D-pad" (against v0.6.0).

   The game's item bar is its sequence's ShortCut.module: L or R held in play pauses the game and opens the bar's screens,
   their release closes them. With the Radial menus row on, the bar's screen is never opened (hos_radial_screen, at the start
   of the sequence's open-screen and close-screen nodes: nx2/oot_patches.py patch_radial; its background, the paused game's
   blurred picture, still is): the game decides when the bar would show, and a radial menu shows instead for as long as it
   would have, the gear's for L and the items' for R (the last of the two pressed). The pause stays the game's own.

   What runs where:
   - the pad read (hos_radial_pad_read, nn_hid.c npad_states) decides: a radial menu opened, a slot picked, a D-pad press. It
     reads the game (gpu/vk/oot_game_data.h: inside the heap and the image alone, never faulting) and changes nothing of it.
   - what is to change in the game is queued (acts) and made at Link's next update (hos_radial_player, from hos_main.c
     hos_oot_lift_player under the debug tools' lock): through the game's own setters, as the Inventory page's pouch edits
     are, on the same thread and lock. The game's own remove (f_833c4fa0, which oot_pouch_change calls there) sets a pouch
     member through f_80464840 and then calls f_80f401b0(the pouch, 0): the same two calls a gear put on makes here.
     (The contribution called the setters from the pad read itself, on whatever thread reads the pad.)
   - the HUD's D-pad icons are reset on the HUD screen's own update (hos_radial_screen_tick), or inside the animation calls
     the game makes for them (hos_radial_dpad_icon). */
#include "radial_menu_game.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "../gpu/vk/oot_game_data.h"
#include "../gpu/vk/vk_api.h"

const MkwVkRadialMenu *rx_radial_menu(void);   /* (rx_backend.c) */
int hos_input_movie_active(void);              /* (input_movie.c) */
int64_t hos_oot_player_seen_ns(void);           /* (hos_main.c: when Link's update last ran, 0 never) */

/* the guest memory the reads may touch, as host/oot_sprint.c readable(): the heap (committed as it is touched) and the image */
static OotDataMem mem_now(void) {
    OotDataMem m;
    m.base = (const uint8_t *)GP(0);
    m.heap_lo = HOS_HEAP_BASE, m.heap_hi = HOS_HEAP_BASE + __atomic_load_n(&hos_heap_size, __ATOMIC_RELAXED);
    m.image_lo = hos_image_base, m.image_hi = hos_image_end;
    return m;
}
static uint64_t rd_ptr(const OotDataMem *m, uint64_t a) { return oot_data_ptr(m, a); }
static int child_now(const OotDataMem *m) {
    int child = 1;
    oot_data_flag(m, "Sequence_IsChildhood", &child);
    return child;
}

/* ---- the game's own setters, as host/hos_main.c calls them (oot_gd_set, oot_pouch_count): a frame below the stack, the
   context kept and put back, a function the lift does not have left alone. Each named through the lifted code: */

/* f_80400980(manager, the value's hash, the name's hash): an enum of the game data, queued for the manager's next update
   (it probes the manager's enum table, +0x260/+0x26c, and puts the pair in its queue at +0x278). Only for an enum the game has */
static int enum_set(Ctx *c, const OotDataMem *m, const char *name, const char *value) {
    A64Fn set = a64_lookup(0x80400980ULL);
    const uint64_t mgr = oot_data_gdm(m);
    if (!set || !mgr || !oot_data_entry(m, 6, 0x38, oot_data_hash(name))) return 0;
    const Ctx saved = *c;
    c->x[31] = (c->x[31] - 0x100) & ~0xfULL;
    c->x[0] = mgr, c->x[1] = oot_data_hash(value), c->x[2] = oot_data_hash(name);
    set(c);
    *c = saved;
    return 1;
}

/* f_80464840(manager, &the text's char *, the struct's handle, the member's name's hash): a text member of a game data struct,
   queued for the manager's next update as the Equipment page's (and the game's own remove, f_833c4fa0) sets one. The handle
   as the setter reads it: +0 the struct's entry (kind 32, its members' table at +8, their count at +0x14), +12 a byte whose
   bit 0 is clear (its plain path). The handle, the char * and the text go below the stack */
static int text_member_set(Ctx *c, const OotDataMem *m, const char *strct, const char *member, const char *value) {
    A64Fn set = a64_lookup(0x80464840ULL);
    const uint64_t mgr = oot_data_gdm(m), desc = oot_data_entry(m, 32, 0x20, oot_data_hash(strct));
    const size_t n = strlen(value) + 1;
    if (!set || !mgr || !desc || n > 64) return 0;
    const Ctx saved = *c;
    const uint64_t frame = (c->x[31] - 0x100) & ~0xfULL, handle = frame + 0x80, ptr = handle + 0x10, text = ptr + 0x10;
    recomp_store64_sp(c, handle, desc);
    recomp_store64_sp(c, handle + 8, 0);
    memcpy(A64_PTR(text), value, n);   /* (text + 64 <= frame + 0x100: below the caller's stack pointer) */
    recomp_store64_sp(c, ptr, text);
    c->x[31] = frame;
    c->x[0] = mgr, c->x[1] = ptr, c->x[2] = handle, c->x[3] = oot_data_hash(member);
    set(c);
    *c = saved;
    return 1;
}

/* f_806a2b20(manager, the value, the hash): a Bool, the game's own SetBool (host/hos_main.c oot_gd_set). Only for a Bool the
   game has */
static int bool_set(Ctx *c, const OotDataMem *m, uint32_t hash, int on) {
    A64Fn set = a64_lookup(0x806a2b20ULL);
    const uint64_t mgr = oot_data_gdm(m);
    if (!set || !mgr || !oot_data_entry(m, 0, 0x18, hash)) return 0;
    const Ctx saved = *c;
    c->x[31] = (c->x[31] - 0x100) & ~0xfULL;
    c->x[0] = mgr, c->x[1] = (uint64_t)(on != 0), c->x[2] = hash;
    set(c);
    *c = saved;
    return 1;
}

/* f_80f401b0(the pouch, 0): the pouch takes Link's equipment again from the game data (PlayerStatus is its copy there), as
   the sequence's SeqOneShotPouchTargetSyncEquipmentIndex does after a save's load and the game's own remove after its member
   set; Link then makes the equipment's actors. The pouch: [[main+0x4c7e0d0]], as its callers load it (f_80f40110,
   f_80f40160, f_82971f50: x8 = page + 208, 0x84c9e0d0) */
static void pouch_take_equipment(Ctx *c, const OotDataMem *m) {
    A64Fn sync = a64_lookup(0x80f401b0ULL);
    const uint64_t slot = rd_ptr(m, OOT_DATA_MAIN + 0x4c7e0d0), pouch = slot ? rd_ptr(m, slot) : 0;
    if (!sync || !pouch) return;
    const Ctx saved = *c;
    c->x[31] = (c->x[31] - 0x100) & ~0xfULL;
    c->x[0] = pouch, c->x[1] = 0;
    sync(c);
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

/* the boots and the head's piece (a mask, the Lens of Truth) are worn by a Bool of the game data beside their PlayerStatus
   member, which keeps the piece while it is off (the game's own D-pad down and up set and clear it: its press puts the
   member's piece on). Their names are not in the game's files: the game data list's hashes (the contribution's) */
#define WORN_BOOT 0xa6719419u
#define WORN_HEAD 0xc27c80fbu

/* the pouch told of a gear put on, once the manager has taken the member (its text reads it back) or a second on */
static char sync_key[48], sync_value[64];
static int64_t sync_until;

static void gear_put_on(Ctx *c, const OotDataMem *m, const char *member, const char *gear) {
    char key[48], now[64] = "";
    snprintf(key, sizeof key, "PlayerStatus.%s", member);
    oot_data_text(m, key, now);
    const uint32_t worn = !strcmp(member, "EquipBoot") ? WORN_BOOT : !strcmp(member, "EquipHeadArmor") ? WORN_HEAD : 0;
    int worn_now = 0;
    const int on = !strcmp(now, gear) && (!worn || (oot_data_flag_hash(m, worn, &worn_now) && worn_now));
    if (on && !worn) return;   /* (a sword, a shield or a tunic worn already) */
    if (!on && !text_member_set(c, m, "PlayerStatus", member, gear)) {
        hos_log("radial menus: %s %s not put on: the game data has no such member", member, gear);
        return;
    }
    if (worn) bool_set(c, m, worn, !on);   /* (worn: taken off, the piece kept, as the game's own D-pad does) */
    snprintf(sync_key, sizeof sync_key, "%s", key), snprintf(sync_value, sizeof sync_value, "%s", gear);
    sync_until = hos_now_ns() + 1000000000LL;
}

void hos_radial_player(Ctx *c) {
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
        if (got[i].kind == ACT_ASSIGN)
            enum_set(c, &m, child_now(&m) ? "PlayerStatus.AssignableItem.Child" : "PlayerStatus.AssignableItem.Adult", got[i].value);
        else if (got[i].kind == ACT_GEAR)
            gear_put_on(c, &m, got[i].member, got[i].value);
        __atomic_store_n(&act_taken, got[i].ticket, __ATOMIC_RELEASE);
    }
    if (sync_until) {   /* (once the change is in the game data, or a second on) */
        char now[64] = "";
        oot_data_text(&m, sync_key, now);
        if (!strcmp(now, sync_value) || hos_now_ns() >= sync_until) sync_until = 0, pouch_take_equipment(c, &m);
    }
}

/* ---- the item bar's screen left out while a radial menu stands for it */

/* the sequence's item bar: its screen's open left out here (hos_radial_screen) and its close not seen yet: the close is left
   out too, whatever the row says by then. bar_open: the pad read's view, which a close the sequence never made lets go */
static volatile int bar_skipped, bar_open;
static int last_kind = 2;   /* (the radial menu L or R asked for: the last of the two pressed, 1 the gear's, 2 the items') */

int hos_radial_screen(Ctx *c, int open) {
    const OotDataMem m = mem_now();
    const uint64_t node = c->x[0], param = rd_ptr(&m, node + 32) & ~3ULL, text = param ? rd_ptr(&m, param) : 0;
    char name[16] = "";
    if (!text || !oot_data_rd(&m, text, name, sizeof name - 1)) return 0;
    name[sizeof name - 1] = 0;
    if (strcmp(name, "ShortCut_00")) return 0;   /* (its background, ShortCutBG_00, opens: the paused game's blurred picture) */
    if (open) {
        const MkwVkRadialMenu *w = rx_radial_menu();
        if (!w || !w->enabled()) return 0;
        __atomic_store_n(&bar_skipped, 1, __ATOMIC_RELEASE);
        __atomic_store_n(&bar_open, 1, __ATOMIC_RELEASE);
    } else {
        if (!__atomic_exchange_n(&bar_skipped, 0, __ATOMIC_ACQ_REL)) return 0;   /* (the game opened it: the game closes it) */
        __atomic_store_n(&bar_open, 0, __ATOMIC_RELEASE);
    }
    /* (done, as the node marks itself at its end: the top bit, its count kept) */
    const uint32_t v = recomp_load32(c, node + 24);
    recomp_store32(c, node + 24, 0x80000000u | (v & 0x3fffffffu));
    return 1;
}

/* ---- the HUD's D-pad: its icons' animations IsOcarinaVisible (+48), IsHeadVisible (+64), IsBootVisible (+72) and
   IsNaviIconVisible (+88) of its controller (f_833dad80 stores them there from its layout, +32), kept at their start (off)
   while the Assignable D-Pad is on: the D-pad's items show around it instead (gpu/vk/radial_menu_draw.cpp) */
static volatile uint64_t dpad_hud;
static const int dpad_icon_at[4] = {48, 64, 72, 88};

void hos_radial_dpad_hud(uint64_t hud) { __atomic_store_n(&dpad_hud, hud, __ATOMIC_RELEASE); }

/* the D-pad's own picture, the button font's D-pad in its text pane T_ShortCutUD_00, found through the layout's
   find-pane-by-name (f_8045e1e0: the layout, the name; it reads the pane's flags at +168 itself), hidden while the Assignable
   D-Pad is on: bit 0 of the pane's flags is its visibility (the contribution's, as the game's own hiding of a layout's root
   shows). Called on the HUD's own update or inside its animation calls */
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
        const uint64_t frame = (c->x[31] - 0x100) & ~0xfULL, at = frame + 0x80;
        memcpy(A64_PTR(at), name, sizeof name);
        c->x[31] = frame;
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

/* each icon's animation put at its start (f_802f0fe0, as hos_radial_dpad_icon does to their next show), which leaves the icon
   off; the game shows them again itself when the Assignable D-Pad is turned off (their next show) */
static void dpad_icons_off(Ctx *c, const OotDataMem *m, uint64_t hud) {
    A64Fn reset = a64_lookup(0x802f0fe0ULL);
    if (!reset) return;
    for (int i = 0; i < 4; i++) {
        const uint64_t anim = rd_ptr(m, hud + dpad_icon_at[i]);
        if (!anim) continue;
        const Ctx saved = *c;
        c->x[31] = (c->x[31] - 0x100) & ~0xfULL;
        c->x[0] = anim;
        reset(c);
        *c = saved;
    }
}

/* (the hook at the head of the show, f_802f0f00, and of the frame, f_802f2d90, with the animation in x0: 1 when it was one of
   the D-pad's icons, put at its start here instead (f_802f0fe0 on the same context, as a call in its place), and the hooked
   function is to return at once) */
int hos_radial_dpad_icon(Ctx *c, uint64_t anim) {
    const uint64_t hud = __atomic_load_n(&dpad_hud, __ATOMIC_ACQUIRE);
    if (!hud || !anim) return 0;
    const OotDataMem m = mem_now();
    int mine = 0;
    for (int i = 0; i < 4 && !mine; i++) mine = rd_ptr(&m, hud + dpad_icon_at[i]) == anim;
    if (!mine) return 0;
    const MkwVkRadialMenu *w = rx_radial_menu();
    const int on = w && w->dpad_mode();   /* (with an Assignable D-Pad: the game's own D-pad otherwise) */
    dpad_glyph(c, &m, hud, on);
    A64Fn reset = on ? a64_lookup(0x802f0fe0ULL) : NULL;
    if (!reset) return 0;
    reset(c);   /* (x0 the animation still: the hook is the function's first line) */
    return 1;
}

/* the HUD's screen: the one whose +816 is the D-pad's controller (its setup, f_83415d20, makes the controller, keeps it there
   and hands it to f_833dad80). On its update the icons go off when the Assignable D-Pad comes on, and its picture shows again
   when it goes off */
void hos_radial_screen_tick(Ctx *c, uint64_t screen) {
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

/* ---- the pause menu's page (0 Collection, 1 Equipment, 2 Items, 3 System; -1 none seen) and its focused pane, as its focus
   handler f_802ed660 (screen, pane) sees them (host/oot_menu.c hos_oot_menu_focus, the one hook there, tells): the pane's
   page object (+32, or through +32 then +48 for a pane in a part: flag 0x20 of +65), named at +128 -> +248 -> +24 */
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
static int button_middle(const OotDataMem *m, uint64_t button, float *x, float *y) {
    float mx[12], b[4], c2[2], s2 = 0;
    const uint64_t box = button ? rd_ptr(m, button + 0x58) : 0;
    if (!box || !oot_data_rd(m, box + 0x28, mx, sizeof mx) || !oot_data_rd(m, box + 0x84, b, sizeof b)) return 0;
    if (!(mx[0] > 1e-3f) || !(mx[4] > 1e-3f)) return 0;
    const float w = mx[0] * b[2], h = mx[4] * b[3];
    *x = mx[9] + mx[0] * b[0] + w * 0.5f, *y = mx[10] + mx[4] * b[1] + h * 0.5f;
    if (oot_data_rd(m, box + 0xd8, &s2, 4) && s2 > 1e-3f && oot_data_rd(m, box + 0xfc, c2, sizeof c2) &&
        c2[0] - *x < w && *x - c2[0] < w && c2[1] - *y < h && *y - c2[1] < h)
        *x = c2[0], *y = c2[1];
    return 1;
}

/* ---- the pad read */

/* a press of the game's own D-pad made for it (an ocarina played): its bit and the reads it is held for, once the game's
   sequence has closed the bar and the game runs again (a press while it closes is the bar's); the game's pad: Up 13,
   Right 14 (Navi), Down 15, Left 12 (the ocarina) */
static int game_dpad_bit = -1, game_dpad_reads;

/* a value from a radial menu or the D-pad used: an ocarina played (the game's D-pad left), a gear worn (or taken off: the
   boots, a mask, the Lens), the rest put on the game's own item button (its AssignableItem). The ticket of that last one */
static uint32_t use_value(const MkwVkRadialMenu *w, const char *value) {
    if (!value) return 0;
    if (!strncmp(value, "Item_Ocarina_", 13)) return game_dpad_bit = 12, game_dpad_reads = 0, 0;
    const char *member = w->gear_member(value);
    if (member) return act_put(ACT_GEAR, member, value), 0;
    return act_put(ACT_ASSIGN, NULL, value);
}

void hos_radial_pad_read(Ctx *c, uint64_t *buttons, int32_t stick[4]) {
    (void)c;
    const MkwVkRadialMenu *w = rx_radial_menu();
    static uint64_t was;
    static int idle;   /* (reads with neither L nor R held while the bar is taken as open: a close the sequence never made) */
    static int use_dir = -1, use_reads;
    static uint32_t use_ticket;
    static int64_t use_at;
    static int pending_kind, pending_slot = -1, pending_wait;
    const int on = w && !hos_input_movie_active() && (w->enabled() || w->dpad_mode());
    if (!on) {   /* (both rows off, or an input recording: the pad as it is, the state let go) */
        was = *buttons, idle = 0, use_dir = -1, pending_slot = -1, game_dpad_bit = -1;
        if (w) w->menu_page(-1);
        return;
    }
    const OotDataMem m = mem_now();
    const int64_t seen = hos_oot_player_seen_ns();
    const int link = seen && hos_now_ns() - seen < 250000000LL;   /* (Link's update runs: in play, not paused) */
    w->game_state(m.heap_lo, m.heap_hi, m.image_lo, m.image_hi, link);
    const int mode = w->dpad_mode();   /* (the Assignable D-Pad: 0 the game's own, 1 three slots and Navi, 2 four slots) */
    const int paused = oot_data_paused(&m);
    const uint64_t pressed = *buttons & ~was;
    was = *buttons;
    if (pressed >> 6 & 1) last_kind = 1;
    else if (pressed >> 7 & 1) last_kind = 2;
    int open = __atomic_load_n(&bar_open, __ATOMIC_ACQUIRE);
    if (open && !(*buttons >> 6 & 1) && !(*buttons >> 7 & 1) && ++idle > 30) __atomic_store_n(&bar_open, 0, __ATOMIC_RELEASE), open = 0;
    if (!open) idle = 0;
    /* the pause menu's Items and Equipment pages (and the Collection's ocarinas), with an Assignable D-Pad: the D-pad's items
       show (gpu/vk/radial_menu_draw.cpp), and a D-pad press puts what the cursor is on there; the D-pad does not move the
       cursor meanwhile (the stick does). Its page is forgotten once the game runs again */
    {
        int page = __atomic_load_n(&menu_page, __ATOMIC_ACQUIRE);
        if (!paused) __atomic_store_n(&menu_page, -1, __ATOMIC_RELEASE), page = -1;
        if (page != 0 && page != 1 && page != 2) page = -1;
        w->menu_page(page == 0 ? 3 : page);
        if (page >= 0 && mode) {
            static const int bits[4] = {13, 14, 15, 12};
            for (int d = 0; d < 4; d++)
                if (pressed >> bits[d] & 1) {
                    char name[64];
                    float x = 0, y = 0;
                    if (menu_slot_name(&m, page, name, sizeof name)) {
                        const int at = button_middle(&m, __atomic_load_n(&menu_pane, __ATOMIC_ACQUIRE), &x, &y);
                        w->dpad_put_item(d, name, at, x, y);
                    }
                }
            *buttons &= ~(0xfull << 12);
        }
    }
    /* in play, with an Assignable D-Pad, the D-pad is its items' (gpu/vk/radial_menu.h), not the game's: a direction's press
       uses its item (use_value; one put on the game's item button: ZR (9) held while the direction is held, from 3 reads after
       the game took it on, 9 at least; given up a second on when Link's update has not taken it). With three slots and Navi,
       up held is the game's right held (Navi) */
    static const int item_bits[4] = {13, 14, 15, 12};
    if (mode && !open && link && !paused && !oot_data_event(&m)) {
        const int navi = mode == 1 && (*buttons >> 13 & 1);
        if (use_dir < 0)
            for (int d = mode == 1 ? 1 : 0; d < 4; d++) {
                if (!(pressed >> item_bits[d] & 1)) continue;
                const char *member = NULL, *item = w->dpad_equip(d), *gear = item ? NULL : w->dpad_gear(d, &member);
                if (gear) act_put(ACT_GEAR, member, gear);
                else if ((use_ticket = use_value(w, item))) use_dir = d, use_reads = 0, use_at = hos_now_ns();
                break;
            }
        const int held = use_dir >= 0 && (*buttons >> item_bits[use_dir] & 1);
        *buttons &= ~(0xfull << 12);
        if (navi) *buttons |= 1ull << 14;
        if (use_dir >= 0) {
            if (!act_done(use_ticket)) {
                if (hos_now_ns() - use_at > 1000000000LL) use_dir = -1;
            } else {
                if (++use_reads > 3 && (held || use_reads <= 9)) *buttons |= 1ull << 9;
                if (!held && use_reads > 9) use_dir = -1;
            }
        }
    } else {
        use_dir = -1;
    }
    if (game_dpad_bit >= 0 && !open && !paused && game_dpad_reads < 8) *buttons |= 1ull << game_dpad_bit, game_dpad_reads++;
    if (game_dpad_reads >= 8) game_dpad_bit = -1, game_dpad_reads = 0;
    w->pad(buttons, stick, stick + 2, open ? last_kind : 0);
    /* a radial menu's slot used at its close, 12 reads on (once the game's sequence has closed the bar): the gear's worn, the
       items' used */
    int used_kind = 0, used_slot = -1;
    if (w->used(&used_kind, &used_slot)) pending_kind = used_kind, pending_slot = used_slot, pending_wait = 12;
    if (pending_slot >= 0 && --pending_wait <= 0) {
        const char *member = NULL, *gear = pending_kind == 1 ? w->gear_equip(pending_slot, &member) : NULL;
        if (gear) act_put(ACT_GEAR, member, gear);
        else if (pending_kind == 2) use_value(w, w->equip(pending_slot));
        pending_slot = -1;
    }
}
