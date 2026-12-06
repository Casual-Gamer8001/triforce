/* (Triforce) World-space UI in made frames: which draws are a speech bubble's, and the flag the NVN recorders turn into a
   NOP_UI_TAG record (host/hos_ui_tag.h has the whole idea and the marker's logic).

   The picture drawer and the text drawer are sibling classes (vtables 0x8489ae08 and 0x8489aec8), each with its own pack (slot 4) and
   draw (slot 5), the same shape: x19/x0 the drawer, the pane in x20 at the pack, the three packed words at sp+8 which the drawer keeps
   at +0x48. ([drawer+8] of a text drawer is the text box's object, the string at +0x118: not a pane with a layout.)
   (The layouts are listed in hos_ui_world_layout, host/hos_ui_tag.h.)
   - hos_ui_world_pack / hos_ui_world_pack_text: the pack sites (main+0x15306f4, f_815505b0, and main+0x153cd44, f_8155cbe0,
     nx2/oot_wide.py): a bubble's drawer is noted with those words, by the pane's layout's name (pane +0x18 -> layout +0xf8 -> res
     +0x18, as host/hos_wide_ui.c reads it); another pane's drawer is forgotten.
   - hos_ui_world_draw: the wrappers nx2/oot_patches.py makes around f_81550720 (the picture drawer's draw), f_8155cd80 (the text
     drawer's draw), x0 the drawer, and f_81559230 (the text's effect passes, outline and shadow: x1 the pane, the drawer at [x1+8]). Set the flag while the body runs, put it back on every way out. A draw is a bubble's when its
     drawer is in the pack's table with the same words: the table alone, for both.
   The pack and the draws of a drawer do NOT share a thread (a drawer is packed rarely, on whichever worker sets its picture up, and
   drawn every frame on another), so the drawer table is shared (a seqlock per slot, host/hos_ui_tag.h: no lock on the draw path).
   The layout cache stays per thread: it is a pure cache of "this layout pointer, with this res and name, is/is not a bubble's",
   re-checked against the guest's res and name on every use, so each thread may fill its own and none can hold a wrong answer for
   another. A drawer destroyed and rebuilt at the same address for another picture is told by its words (the record compare guard).
   Nothing runs without hos_ui_world_set(1), which the renderer calls while frames are made and RX_VK_FG_WORLD_HUD is not 0. */
#include "hos.h"
#include "hos_ui_tag.h"

_Thread_local int hos_ui_tag_now;
volatile int hos_ui_tag_ever;
static int world_on;

/* (counts: how many speech bubbles' pictures and texts were packed and how many picture and text draws were tagged, each logged at its
   first and every 4096th, so a game run tells "packed, none drawn" and "pictures but no text" from working. The renderer's lines
   "world-space UI: ... tagged draws reached the replay" are the other end) */
static HosUiCount pack_n, pack_text_n, pic_draws, text_draws, effect_draws;
static void count_note(HosUiCount *c, const char *what) {
    const uint64_t k = hos_ui_count_add(c);   /* (the value this call's own add made, not a later read of a count other threads move) */
    if (!hos_ui_count_logs(k)) return;
    hos_log("world UI: %llu %s (%llu pictures and %llu texts packed, %llu picture draws, %llu text draws and %llu text effect draws tagged in all)",
            (unsigned long long)k, what, (unsigned long long)__atomic_load_n(&pack_n.n, __ATOMIC_RELAXED),
            (unsigned long long)__atomic_load_n(&pack_text_n.n, __ATOMIC_RELAXED), (unsigned long long)__atomic_load_n(&pic_draws.n, __ATOMIC_RELAXED),
            (unsigned long long)__atomic_load_n(&text_draws.n, __ATOMIC_RELAXED),
            (unsigned long long)__atomic_load_n(&effect_draws.n, __ATOMIC_RELAXED));
}

enum { PANE_LAYOUT = 0x18, LAYOUT_RES = 0xf8, RES_NAME = 0x18, DRAWER_WORDS = 0x48, PACK_OUT = 8, SLOTS = 64 };

typedef struct { uint64_t layout, res, lname; int world; } LayoutHit;
static _Thread_local LayoutHit layout_hits[SLOTS];
static HosUiDrawers drawers;   /* (shared by every thread) */

/* A layout's name is a world-space UI's: the guest string read (64 characters at most) */
static int name_is_world(uint64_t g) {
    char name[65];
    if (!g) return 0;
    for (int i = 0; i < 64; i++) {
        name[i] = (char)recomp_load8(NULL, g + (uint64_t)i);
        if (!name[i]) return hos_ui_world_layout(name);
    }
    return 0;
}

/* by the layout's pointer, the answer kept; the layout's res and name read each time (a layout freed and another made at its
   address names another file) */
static int layout_is_world(uint64_t layout) {
    if (!layout) return 0;
    const uint64_t res = recomp_load64(NULL, layout + LAYOUT_RES);
    const uint64_t lname = res ? recomp_load64(NULL, res + RES_NAME) : 0;
    LayoutHit *h = &layout_hits[(layout >> 4) % SLOTS];
    if (h->layout == layout && h->res == res && h->lname == lname) return h->world;
    h->layout = layout, h->res = res, h->lname = lname;
    h->world = name_is_world(lname);
    return h->world;
}

static int pane_is_world(uint64_t pane) {
    return pane && layout_is_world(recomp_load64(NULL, pane + PANE_LAYOUT));
}

/* a drawer a pack noted, whose three packed words (+0x48) are still the ones noted: a bubble's picture or text drawer. (The one
   test of the table, for the picture draw and the text draw.) */
static int drawer_is_world(Ctx *c, uint64_t drawer) {
    uint64_t saved[3];
    if (!hos_ui_drawers_get(&drawers, drawer, saved)) return 0;
    uint64_t now[3];
    for (int k = 0; k < 3; k++) now[k] = recomp_load64(c, drawer + DRAWER_WORDS + 8 * (uint64_t)k);
    return hos_ui_record_matches(saved, now);
}

void hos_ui_world_set(int on) {
    on = on ? 1 : 0;
    if (__atomic_load_n(&world_on, __ATOMIC_RELAXED) == on) return;
    __atomic_store_n(&world_on, on, __ATOMIC_RELAXED);
    static int logged;
    if (on && !logged) {
        logged = 1;
        hos_log("world UI: speech bubbles are drawn into the HUD-free picture too while frames are made (RX_VK_FG_WORLD_HUD=0: off)");
    }
}

/* nx2/oot_wide.py, after a drawer's pack packed its record (x19 the drawer, x20 the pane), before the drawer keeps the words */
static void world_pack(Ctx *c, HosUiCount *n, const char *what) {
    if (!__atomic_load_n(&world_on, __ATOMIC_RELAXED)) return;
    const uint64_t drawer = c->x[19];
    if (!pane_is_world(c->x[20])) {
        hos_ui_drawers_forget(&drawers, drawer);
        return;
    }
    uint64_t words[3];
    for (int k = 0; k < 3; k++) words[k] = recomp_load64(c, c->x[31] + PACK_OUT + 8 * (uint64_t)k);
    hos_ui_drawers_note(&drawers, drawer, words);
    count_note(n, what);
}

/* the picture pack, f_815505b0 (main+0x15306f4) */
void hos_ui_world_pack(Ctx *c) { world_pack(c, &pack_n, "pictures packed"); }
/* the text drawer's pack, f_8155cbe0 (main+0x153cd44) */
void hos_ui_world_pack_text(Ctx *c) { world_pack(c, &pack_text_n, "texts packed"); }

/* nx2/oot_patches.py, the entry of f_81550720 (kind 0, picture), f_8155cd80 (kind 1, text) and f_81559230 (kind 2, the text's
   effect passes: outline and shadow, which the pane draw at main+0x1538880 calls instead of the plain f_8154abb0 when the pane has a
   text effect; f_81559230 draws them itself and calls f_8154abb0 for the main text). Kinds 0 and 1 have the drawer in x0; kind 2 has
   the pane in x1 and the drawer at [x1+8] (x0 is not read; x1 = 0 is not a bubble's). body is the game's function. The flag stays as
   it was outside a bubble, and is put back on every way out of body, so a nested wrapper (f_8155cd80 inside f_81559230) leaves the
   outer one's tag on. The decision is the table's alone for all kinds. */
void hos_ui_world_draw(Ctx *c, A64Fn body, int kind) {
    int world = 0;
    if (__atomic_load_n(&world_on, __ATOMIC_RELAXED)) {
        if (kind == 2) {
            const uint64_t pane = c->x[1];
            if (pane) world = drawer_is_world(c, recomp_load64(c, pane + 8));
        } else {
            world = drawer_is_world(c, c->x[0]);
        }
    }
    if (!world) {
        body(c);
        return;
    }
    if (kind == 2) count_note(&effect_draws, "text effect draws tagged");
    else if (kind == 1) count_note(&text_draws, "text draws tagged");
    else count_note(&pic_draws, "picture draws tagged");
    const int before = hos_ui_tag_now;
    hos_ui_tag_now = 1;
    hos_ui_tag_ever = 1;
    body(c);
    hos_ui_tag_now = before;
}
