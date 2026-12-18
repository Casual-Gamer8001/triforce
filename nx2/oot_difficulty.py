# SPDX-License-Identifier: GPL-3.0-or-later
"""Gameplay > Mechanics > Difficulty for Ocarina of Time 1.1.1 (host/oot_difficulty.c): C added after an instruction of the
game (a64_lift.py Lifter.after).

- S, the Life component's step (main+0x49d8c0, f_804bd8c0: x19 the Life, its life [[x19 + 0x1c10] + 8]), after `add w9, w10, w9`
  at main+0x49dcb0 (0x804bdcb0), w9 the damage dealt to it this frame, before it is stored at +0x1cb0 and taken off:
  hos_oot_difficulty_life_step may change it (an enemy's divided by its HP Modifier, Link's multiplied by his attacker's DMG).
  Installed before any other C at that address, so it comes first.

The supported build alone (its build id); the hook's words are checked, and it is left out when they differ.
"""

MAIN = 0x80020000   # (main's base in this image: nx2/eden_image.py)
BUILD_ID = "e0f3ccfaf50065ae4ea01eb5aeb13b1a45da3348"   # (the supported build: nx2/oot_patches.py LIFE_BUILD_ID)

LIFE_STEP_TEXT = ("{ extern int32_t hos_oot_difficulty_life_step(uint64_t life, int32_t now, int32_t sum); "
                  "const uint64_t df_v = recomp_load64(c, c->x[19] + 7184); const int32_t df_life = df_v ? (int32_t)recomp_load32(c, df_v + 8) : 0; "
                  "c->x[9] = (uint32_t)hos_oot_difficulty_life_step(c->x[19], df_life, (int32_t)(uint32_t)c->x[9]); }   "
                  "/* (nx2/oot_difficulty.py: the Difficulty's Life step, S) */")

# (a name, the main offset the C goes after, the words checked: (main offset, the instruction word), and the C)
HOOKS = (
    ("life step", 0x49dcb0,
     ((0x49dcac, 0x0b0b014a),    # add w10, w10, w11
      (0x49dcb0, 0x0b090149),    # add w9, w10, w9: the frame's damage sum
      (0x49dcb4, 0xb940726a),    # ldr w10, [x19, #0x70]
      (0x49dcb8, 0xb91cb269)),   # str w9, [x19, #0x1cb0]
     LIFE_STEP_TEXT),
)


def _word(img, pc):
    try:
        return img.word(pc)
    except Exception:
        return None


def install(lifter, img, build_id):
    """The hooks into lifter.after, before what is there; each left out when the build or one of its words differs. Returns how
    many went in"""
    if build_id != BUILD_ID:
        print("difficulty: build %s is not %s: no hooks" % (build_id or "?", BUILD_ID))
        return 0
    n = 0
    for name, site, words, text in HOOKS:
        bad = next(((off, want, _word(img, MAIN + off)) for off, want in words if _word(img, MAIN + off) != want), None)
        if bad:
            off, want, have = bad
            print("difficulty: %s: main+%#x holds %s, not %08x: left out" % (name, off, "?" if have is None else "%08x" % have, want))
            continue
        pc = MAIN + site
        lifter.after[pc] = text + ("\n" + lifter.after[pc] if pc in lifter.after else "")
        n += 1
    print("difficulty: %d of %d hooks (the Life step's S)" % (n, len(HOOKS)))
    return n
