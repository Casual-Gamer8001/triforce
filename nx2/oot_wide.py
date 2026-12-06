"""Widescreen and ultrawide for Ocarina of Time 1.1.1: C added after a few instructions of the game (a64_lift.py Lifter.after).

The game draws a 2560x1440 picture whatever the screen and renders its scene at 1920x1080; its cameras use a 16:9 ratio.
With these patches the picture takes the window's shape (the height stays the game's, the width grows on an ultrawide
screen and shrinks on a 16:10 or 4:3 one), the 16:9 cameras take the picture's ratio, the HUD and menus keep their 16:9
shape in the middle of a wider picture (a narrower one: its whole width), story movies keep their 16:9 shape (in that
middle 16:9, or across a narrower picture with bars above and below), title movies fill the picture up to 12:5,
and the picture a save keeps shows that middle 16:9 (a narrower picture: its middle band, at the texture's shape). Every patch reads host globals
(host/hos_wide.c) that stay 0 for a 16:9 window, so the game runs as shipped then.

The sites and what each does come from NX2navi's recomp/patches-v111.txt, where they are credited to Ivan0xFF (MIT,
"The matrix-update, UI and movie sites: Copyright (c) 2026 Ivan0xFF"); the picture and scene size sites are the same
constants that file names; the save picture's site is Hookshot's own (issue 952). Here each is written as C after the
original instruction instead of a replacement of it.
Each site's original instruction word is checked: another game version leaves the site out (and says so).
"""

MAIN = 0x80020000   # (main's base in this image: nx2/eden_image.py)
UI_M00, UI_M11 = "(2.0f / 3840.0f)", "(2.0f / 2160.0f)"   # (the UI's full-screen orthographic projection, 3840x2160 grid)
# (the screens whose UI keeps the whole picture: the item-wheel and pause / system menu backgrounds redraw a capture of
# the whole picture; the event and loading fades cover it. Bit k of host/hos_main.c's hos_wide_keep_mask keeps screen k
# whole; the Insert menu's Ultrawide menus row clears the menus' bit 1 (vk_framegen.cpp): their layout then
# keeps its 16:9 shape in the middle, as the HUD's does, instead of being stretched over the whole picture. Bit 0, the
# item wheel's background (the last frame of play, blurred, HUD and all), and bits 2 and 3, the two fades, keep covering
# it all: bit 0 cleared, that capture went into the middle at twice its width, and a fade in the middle alone left the
# picture showing at its sides while a place loaded)
KEEP_VTABLES = (MAIN + 0x4bed098, MAIN + 0x4be4fb0, MAIN + 0x4be61c8, MAIN + 0x4be7b30)
# ((Triforce) and bit 4, UISystemOverlayScreen (MAIN + 0x4bef4a0): the system menus' header and button guides, and from the
# item wheel's first opening on its background too. host/oot_wide_hud.h keeps it whole only while the wheel's background is
# drawn (vk_framegen.cpp wide_sides): kept whole always, the header and guides that this game's options line up with
# (gpu/vk/game_grid.h) would be stretched over the whole picture)


def _ratio(vreg, base=None):
    """A ratio just loaded into s<vreg>: when it is 16:9 (within 0.01), the picture's; with base, also stored back at +0xb0
    (sead's perspective projection keeps it there, and culling reads it)."""
    store = ("recomp_store32(c, c->x[%d] + 0xb0, _u); " % base) if base is not None else ""
    return ("{ extern volatile float hos_wide_ratio; const float _w = hos_wide_ratio; if (_w > 0.0f) { float _r; "
            "memcpy(&_r, c->vreg[%d], 4); const float _d = _r - (16.0f / 9.0f); if (_d <= 0.01f && _d >= -0.01f) { "
            "uint32_t _u; memcpy(&_u, &_w, 4); a64_vset64(c->vreg[%d], _u); %s} } }   /* (nx2/oot_wide.py: camera ratio) */"
            % (vreg, vreg, store))


def _clearance(vreg):
    """The camera's near-plane clearance sphere keeps the game's ratio, not the picture's: a ratio just loaded into s<vreg>
    that is exactly the picture's becomes 16:9 for that calculation alone. The camera sizes the sphere it keeps clear of walls
    from h = tan(fov / 2) * near, w = h * ratio and sqrt(w * w + h * h); fed a 32:9 picture's ratio (which the camera
    carries since _ratio gave it the picture's) the sphere was 1.8 times its 16:9 size, too big for a crawl passage, and the
    camera stayed at the entrance while Link crawled away. The stored ratio, its other readers, the drawing matrices and
    culling stay the picture's."""
    return ("{ extern volatile float hos_wide_ratio; const float _w = hos_wide_ratio; "
            "if (_w > 0.0f && _w != (16.0f / 9.0f)) { float _r; memcpy(&_r, c->vreg[%d], 4); "
            "if (_r == _w) { "
            "const float _normal = 16.0f / 9.0f; uint32_t _u; memcpy(&_u, &_normal, 4); "
            "a64_vset64(c->vreg[%d], _u); } } }   /* (nx2/oot_wide.py: camera clearance) */" % (vreg, vreg))


def _size(name):
    return ("{ extern volatile uint64_t %s; const uint64_t _s = %s; if (_s) c->x[8] = _s; }   /* (nx2/oot_wide.py: %s) */"
            % (name, name, name))


# (the row goes to the host with the canvas' screen: host/oot_wide_hud.c keeps it for the screens of KEEP_VTABLES, squeezes it
# for the rest, and moves the layouts of its table out to an edge with the Insert menu's Ultrawide HUD row on Screen edges)
HUD = ("{ extern volatile float hos_wide_squeeze; if (hos_wide_squeeze > 0.0f) { float _m00, _m11; "
       "memcpy(&_m00, c->vreg[1], 4); memcpy(&_m11, (const uint8_t *)c->vreg[4] + 4, 4); "
       "if (_m00 == %s && _m11 == %s) { extern void hos_wide_hud_row(Ctx *c, uint64_t screen, float *first, float *move); "
       "float _row[4], _tx; memcpy(_row, c->vreg[1], 16); memcpy(&_tx, c->vreg[6], 4); "
       "hos_wide_hud_row(c, c->x[0] - 0x1b8, _row, &_tx); memcpy(c->vreg[1], _row, 16); memcpy(c->vreg[6], &_tx, 4); } } }"
       "   /* (nx2/oot_wide.py: HUD in the middle 16:9, or at the screen's edges) */"
       % (UI_M00, UI_M11))

# The speech bubble over a talking NPC (BalloonMessage_00): the game anchors it at the speaker's place on the screen times the
# canvas's half size (x * 1920 in s0, y * 1080 in s1, then stp s0, s1 to the bubble), but its screen draws through the HUD's
# projection, which on a picture wider than 16:9 is squeezed across into the middle (HUD, above: times hos_wide_squeeze), so
# the bubble was pulled toward the middle of the screen, away from its speaker. The anchor's x is divided by the squeeze, and
# the bubble lands over its speaker. (The site is the ultrawide IPS mod's, there 1920 / squeeze in place of 1920. A picture
# narrower than 16:9 has a squeeze of 1: nothing changes there, nor at 16:9, where it is 0)
BUBBLE = ("{ extern volatile float hos_wide_squeeze; const float _q = hos_wide_squeeze; "
          "if (_q > 0.0f && _q < 1.0f) { float _x; memcpy(&_x, c->vreg[0], 4); _x /= _q; memcpy(c->vreg[0], &_x, 4); } }"
          "   /* (nx2/oot_wide.py: the speech bubble over its speaker) */")

# Within f_83b7c710 the movie site (main+0x3b5c758) and its SetViewport (main+0x284824) run
# on the same thread. Between 0x83b7c758 and the unconditional call at 0x83b7c78c, only f_809ebaf0 runs; it calls no viewport helper.
# Leave the scissor full width and consume the mark only at SetViewport.
# Keep the movie at 16:9. Inset its left and right bounds on wider pictures, or its top and bottom bounds on
# narrower pictures (16:10, 4:3: the movie filled the whole picture there, squeezed across). The viewport is at
# x29 - 40, with float bounds in left, top, right, bottom order from +8.
MOVIE = ("{ extern int hos_movie_cover_begin(float); extern volatile float hos_wide_ratio; "
         "extern volatile float hos_wide_margin; const float _m = hos_wide_margin; const int _cover = hos_movie_cover_begin(hos_wide_ratio); "
         "if (!_cover && _m > 0.0f) { "
         "const uint64_t _vp = c->x[29] - 40; uint32_t _ua = (uint32_t)recomp_load32(c, _vp + 8), _ub = (uint32_t)recomp_load32(c, _vp + 16); "
         "float _a, _b; memcpy(&_a, &_ua, 4); memcpy(&_b, &_ub, 4); const float _in = (_b - _a) * _m; _a += _in; _b -= _in; "
         "memcpy(&_ua, &_a, 4); memcpy(&_ub, &_b, 4); recomp_store32(c, _vp + 8, _ua); recomp_store32(c, _vp + 16, _ub); } "
         "else if (!_cover) { const float _r = hos_wide_ratio; const float _game = 16.0f / 9.0f; "
         "if (_r > 0.0f && _r < _game * 0.99f) { const uint64_t _vp = c->x[29] - 40; "
         "uint32_t _ua = (uint32_t)recomp_load32(c, _vp + 12), _ub = (uint32_t)recomp_load32(c, _vp + 20); "
         "float _a, _b; memcpy(&_a, &_ua, 4); memcpy(&_b, &_ub, 4); const float _in = (_b - _a) * (1.0f - _r / _game) / 2.0f; "
         "_a += _in; _b -= _in; memcpy(&_ua, &_a, 4); memcpy(&_ub, &_b, 4); "
         "recomp_store32(c, _vp + 12, _ua); recomp_store32(c, _vp + 20, _ub); } } }"
         "   /* (nx2/oot_wide.py: movies at 16:9, with side bars on wider pictures or top and bottom bars on narrower ones) */")

# The save's picture (issue 952): the pause menu draws the whole picture into a 543 x 306 texture, the save's JPEG, through the
# game's viewport-and-scissor helper (f_802a46e0: SetScissor, then SetViewport(x, y, w, h) in w1-w4 from [x8], called by blr x8).
# Wider than 16:9, the whole picture was squeezed into it. That one viewport is made wider than the texture by the picture's
# ratio over 16:9, centred: the middle 16:9 fills the texture (the scissor keeps the texture's), as a 16:9 window would show.
# Narrower than 16:9 (4:3, 16:10) it is made taller instead, by 16:9 over the picture's ratio: the picture's middle band fills
# the texture at its own shape, neither squeezed nor with bars.
THUMB = ("{ extern int hos_movie_cover_viewport(uint64_t *, uint64_t *); "
         "extern volatile float hos_wide_ratio; const float _r = hos_wide_ratio; if (!hos_movie_cover_viewport(&c->x[2], &c->x[4]) && _r > 0.0f && (uint32_t)c->x[1] == 0 "
         "&& (uint32_t)c->x[2] == 0 && (uint32_t)c->x[3] == 543 && (uint32_t)c->x[4] == 306) { "
         "if (_r > 16.0f / 9.0f) { const int _w = (int)(543.0f * _r / (16.0f / 9.0f) + 0.5f); "
         "c->x[1] = (uint32_t)((543 - _w) / 2); c->x[3] = (uint32_t)_w; } "
         "else { const int _h = (int)(306.0f * (16.0f / 9.0f) / _r + 0.5f); "
         "c->x[2] = (uint32_t)((306 - _h) / 2); c->x[4] = (uint32_t)_h; } } }"
         "   /* (nx2/oot_wide.py: the save's picture, the middle 16:9) */")

# ((Triforce) The HUD's layout for a wider screen, and the menus' with Menu sides at Extended (host/hos_wide_ui.c; the sites are
# ozwaldorf's, NotRexed/Hookshot pull request 2843). A 2D layout pane's final transform is made by f_8154cab0 (main+0x152cab0) when
# its dirty bit 6 is set (f_8154caa0 checks it and falls into it); the pane is x0 there and x19 in it. The parent it multiplies
# by is x0 after main+0x152cdd4; main+0x152cd98 is where every path without one joins. The translation is stored at
# main+0x152ce64, before the stored transform is read back to tell whether the children need theirs remade. f_8154ac30 reads a
# pane's size as drawn (ldp s0, s1, [x0, #0x58]). f_8154a730, the calculate pass, skips a pane with no dirty bits at all.
# A picture's draw: f_815505b0 packs its record into the frame's constants (the call to f_8154f1c0 returns them at sp + 8,
# read into x8, x9 at main+0x15306f4), the drawer keeps them at +0x48; f_81550720 (main+0x1530720) draws with them. The pause
# menu's background is drawn in pieces there (Ultrawide menus: Extended). f_81545d60 builds a layout's panes (the layout x19
# after it, main+0x1525ca0). f_8151eb00 sets up a list's engine (the engine x19 after its mov x19, x0, main+0x14feb4c), where
# the engine counts its item slots from its pane's width, once.
UI_FORCE = ("{ extern volatile uint32_t hos_wide_ui_force; if (hos_wide_ui_force) c->x[8] |= 0x40; }"
            "   /* (nx2/oot_wide.py: every pane remakes its transform) */")
# (the calculate pass, f_8154a730, returns at once for a pane with no dirty bits: a pane that never changes would never remake
# its transform. While forced its bit 6 is set where the pass reads the bits, so it reaches f_8154caa0)
UI_FORCE_PASS = ("{ extern volatile uint32_t hos_wide_ui_force; if (hos_wide_ui_force) { c->x[8] |= 0x40; "
                 "recomp_store32(c, c->x[0], (uint32_t)c->x[8]); } }   /* (nx2/oot_wide.py: every pane remakes its transform) */")
UI_PARENT = ("{ extern void hos_wide_ui_parent(uint64_t parent); hos_wide_ui_parent(%s); }"
             "   /* (nx2/oot_wide.py: the pane's parent) */")
UI_PLACED = ("{ extern void hos_wide_ui_placed(Ctx *c, uint64_t pane); hos_wide_ui_placed(c, c->x[19]); }"
             "   /* (nx2/oot_wide.py: the HUD's side panes at the screen's edges) */")
UI_SIZE = ("{ extern void hos_wide_ui_size(Ctx *c, uint64_t pane); hos_wide_ui_size(c, c->x[0]); }"
           "   /* (nx2/oot_wide.py: spanning panes the screen's width) */")
# ((Triforce) the tag call first: it must run with the wide UI off, where hos_wide_ui_bg returns at once; host/hos_ui_tag.c)
UI_BG = ("{ extern void hos_ui_world_pack(Ctx *c); hos_ui_world_pack(c); extern void hos_wide_ui_bg(Ctx *c); hos_wide_ui_bg(c); }"
         "   /* (nx2/oot_wide.py: the pause menu's background in pieces; a speech bubble's picture tagged) */")
# ((Triforce) the text drawer's own pack, f_8155cbe0 = slot 4 of its vtable 0x8489aec8, the sibling of the picture pack f_815505b0: the
# same shape, x19 the drawer, x20 the pane, the words at sp+8. Only the tag call: the wide UI's pause background is pictures only)
UI_TEXT_PACK = ("{ extern void hos_ui_world_pack_text(Ctx *c); hos_ui_world_pack_text(c); }"
                "   /* (nx2/oot_wide.py: a speech bubble's text drawer tagged) */")
UI_BG_DRAW = ("{ extern void hos_wide_ui_bg_draw(Ctx *c); hos_wide_ui_bg_draw(c); }"
              "   /* (nx2/oot_wide.py: the pause menu's background in pieces) */")
UI_BUILT = ("{ extern void hos_wide_ui_built(Ctx *c, uint64_t layout); hos_wide_ui_built(c, c->x[19]); }"
            "   /* (nx2/oot_wide.py: a list widened as it is built) */")
UI_LIST_SETUP = ("{ extern void hos_wide_ui_list_setup(Ctx *c, uint64_t engine); hos_wide_ui_list_setup(c, c->x[19]); }"
                 "   /* (nx2/oot_wide.py: a list widened before its engine counts its slots) */")
UI_SITES = (
    (0x152a730, 0xb9400008, UI_FORCE_PASS),         # ldr w8, [x0]: the calculate pass's first look at the dirty bits
    (0x152caa0, 0xb9400008, UI_FORCE),              # ldr w8, [x0]: the pane's dirty bits
    (0x152cd98, 0xad4207e0, UI_PARENT % "0"),       # ldp q0, q1, [sp, #0x40]: no parent
    (0x152cdd4, 0xb9403008, UI_PARENT % "c->x[0]"), # ldr w8, [x0, #0x30]: the parent's transform
    (0x152ce64, 0xfc04c263, UI_PLACED),             # stur d3, [x19, #0x4c]: the translation stored
    (0x152ac40, 0x2d4b0400, UI_SIZE),               # ldp s0, s1, [x0, #0x58]: the size as drawn
    (0x15306f4, 0xa940a7e8, UI_BG),                 # ldp x8, x9, [sp, #8]: a picture's constants packed, before the drawer keeps them
    (0x153cd44, 0xa940a7e8, UI_TEXT_PACK),          # ldp x8, x9, [sp, #8]: a text's constants packed (f_8155cbe0, as the picture's, only the tag)
    (0x1530740, 0xaa0003f6, UI_BG_DRAW),            # mov x22, x0: a picture drawn (the drawer x0, x1 what it draws with)
    (0x1525ca0, 0x91004260, UI_BUILT),              # add x0, x19, #0x10: a layout's panes built (f_81545d60 returned)
    (0x14feb4c, 0xaa0003f3, UI_LIST_SETUP),         # mov x19, x0: a list's engine about to be set up (f_8151eb00)
)

# AArch64 LDR (immediate, unsigned offset), 32-bit SIMD/FP: fixed fields and
# imm12 scaled by four, Rn and Rt, from the Arm Architecture Reference Manual.
def _ldr_s(rt, rn, offset):
    return (0b1011110101 << 22) | ((offset // 4) << 10) | (rn << 5) | rt


# (main offset, the original instruction word there, the C after it)
SITES = (
    # the picture: the graphics setup and the display settings object build {2560, 1440} in x8 (mov, then this movk)
    (0x1202ee4, 0xf2c0b408, _size("hos_wide_out")),
    (0x31f39f8, 0xf2c0b408, _size("hos_wide_out")),
    # the scene the game's upscaler takes in, {1920, 1080}
    (0x31f3a04, 0xf2c08708, _size("hos_wide_scene")),
    # the camera update copies the camera's ratio (ldr s0, [x19, #0x140]) into the projection the renderer reads
    (0x4c5334, 0xbd414260, _ratio(0)),
    # sead's perspective projection's matrix update (ldp s0, s1, [x0, #0xac]) and its three inlined copies
    (0x3485cc0, 0x2d558400, _ratio(1, 0)),
    (0x4f1e8, 0x2d558ea0, _ratio(3, 21)),
    (0x23b9a8, 0x2d558c00, _ratio(3, 0)),
    (0x33b82c, 0x2d558440, _ratio(1, 2)),
    # the near-plane clearance sphere and its follow-up branch (f_8073a4a0): ldr s10/s14, [x19, #0x51c]
    (0x71a844, _ldr_s(10, 19, 0x51c), _clearance(10)),
    (0x71b624, _ldr_s(14, 19, 0x51c), _clearance(14)),
    # the 2D canvas setup: the layout's projection rows (ldp q1, q4, [x2]); the canvas is x0, its screen 0x1b8 before it
    (0x774368, 0xad401041, HUD),
    # the speech bubble's anchor: after fmul s1, s2, s1 (y * 1080; x * 1920 already in s0)
    (0x20c2c8, 0x1e210841, BUBBLE),
    # the movie layer's draw: its viewport (min x at x29 - 32, max x at x29 - 24) after ldp x9, x8, [x19, #0x18]
    (0x3b5c758, 0xa941a269, MOVIE),
    # the viewport helper's SetViewport, after the call's address is loaded (ldr x8, [x8]), before blr x8
    (0x284824, 0xf9400108, THUMB),
) + UI_SITES   # ((Triforce) host/hos_wide_ui.c's: each returns at once while nothing is planned)


def install(lifter, img):
    """The sites into lifter.after; a site whose word differs (another game version) is left out"""
    n = 0
    tagged = texts = 0   # ((Triforce) sites that took the speech bubbles' tag call (picture, text), host/hos_ui_tag.c)
    for off, word, text in SITES:
        pc = MAIN + off
        try:
            have = img.word(pc)
        except Exception:
            have = None
        if have != word:
            print("widescreen: main+%#x holds %s, not %08x: left out" % (off, "?" if have is None else "%08x" % have, word))
            continue
        lifter.after[pc] = text
        n += 1
        if "hos_ui_world_pack_text" in text:
            texts += 1
        elif "hos_ui_world_pack" in text:
            tagged += 1
    print("widescreen: %d of %d sites" % (n, len(SITES)))
    print("world UI: %d site(s) took the speech bubble tag (%d picture, %d text)%s" %
          (tagged + texts, tagged, texts, "" if tagged and texts else " (a pack site did not match: its draws are not tagged)"))
    return n


# ((Triforce, 12-05) the area title card's frame in strips: host/hos_wide_ui.c's title block) The picture preparation
# f_815505b0 and draw f_81550720, and the arena reset f_8156abc0. Applied to the lifted C by nx2/oot_patches.py apply, before
# the hot list's split (the three can end up in different files: apply pairs them over the whole lift).
TITLE_ALLOC = "c->x[30] = 0x815506f4ULL; f_8154f1c0(c);"
TITLE_PREP = ("c->x[30] = 0x815506f4ULL; "
              "hos_wide_title_prepare(c, c->x[19], c->x[20], c->x[31] + 0x54, c->x[1], c->x[2], c->x[31] + 8, f_8154f1c0);")
TITLE_HEAD = "void f_81550720(Ctx *__restrict A64_NOESC c) {"
TITLE_ORIGINAL = "void hos_wide_title_original_draw(Ctx *__restrict A64_NOESC c) {"
TITLE_RESET_HEAD = "void f_8156abc0(Ctx *__restrict A64_NOESC c) {"
TITLE_RESET = TITLE_RESET_HEAD + "\n    hos_wide_title_reset(c->x[0]); /* retire constants before their arena resets */"
TITLE_DECL = ("extern void hos_wide_title_prepare(Ctx *, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, void (*)(Ctx *));\n"
              "extern int hos_wide_title_draw(Ctx *, void (*)(Ctx *));\n"
              "extern void hos_wide_title_reset(uint64_t);\n")
TITLE_WRAPPER = ("\nvoid f_81550720(Ctx *__restrict A64_NOESC c) {\n"
                 "    if (!hos_wide_title_draw(c, hos_wide_title_original_draw)) hos_wide_title_original_draw(c);\n}\n")


def title_card_file(source):
    """One file's sites: (text, prepare, draw, reset found). apply() checks the three over the whole lift"""
    if source.count('#include "a64.h"\n') != 1:
        return source, 0, 0, 0
    prepared = source.count(TITLE_PREP)
    drawn = source.count(TITLE_ORIGINAL)
    prepare = source.count(TITLE_ALLOC) + prepared
    draw = source.replace(TITLE_WRAPPER, "").count(TITLE_HEAD) + drawn
    reset = source.count(TITLE_RESET_HEAD)
    if reset == 1 and TITLE_RESET not in source:
        source = source.replace(TITLE_RESET_HEAD, TITLE_RESET, 1)
    if prepare == 1 and not prepared:
        source = source.replace(TITLE_ALLOC, TITLE_PREP, 1)
    if draw == 1 and not drawn:
        source = source.replace(TITLE_HEAD, TITLE_ORIGINAL, 1) + TITLE_WRAPPER
    if (prepare == 1 or draw == 1 or reset == 1) and TITLE_DECL not in source:
        source = source.replace('#include "a64.h"\n', '#include "a64.h"\n' + TITLE_DECL, 1)
    return source, prepare, draw, reset


def title_card_original(source):
    """A missing/changed anchor restores all three sites: the game's own draw."""
    return source.replace(TITLE_RESET, TITLE_RESET_HEAD).replace(TITLE_WRAPPER, "").replace(TITLE_ORIGINAL, TITLE_HEAD).replace(TITLE_PREP, TITLE_ALLOC).replace(TITLE_DECL, "")
