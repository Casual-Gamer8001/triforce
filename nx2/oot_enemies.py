# SPDX-License-Identifier: GPL-3.0-or-later
"""NetPlay's enemies for Ocarina of Time 1.1.1 (host/netplay_mobs.c): C added after two instructions of the game (a64_lift.py
Lifter.after), calling host/netplay_mobs_hooks.c.

Ported from Squadala's co-op mod (github.com/daurosk/oot-remake-multiplayer, hookshot/patches/0001-coop-bridge.patch: its
nx2/coop_hooks.py's hold; 0007-coop-actor-events.patch: its nx2/coop_actor_lift.py's delete request; GPL-3.0-or-later):
the same sites, the same words checked, the same C but for the host's names.

- H, the brain hold, after main+0x369dfc (0x80389dfc): main+0x369df8 is `blr x8`, the call whose answer (w0) gives a BSA
  component (x21) its calc bits for the frame; after the next instruction (`ldrh w8, [x21, #0xc4]`, which leaves w0 alone)
  hos_netplay_mobs_hold may change those bits: with HOS_NETPLAY_MOB_HOLD=1 a copy of another player's enemy gets the brain
  skip bit, so its own brain would not move it while its owner's samples do. Off unless asked, as Squadala has it: in the
  lab (12-07) this site ran for other BSA components, never once for a copy's (host/netplay_mobs.c).
- D, the delete request (main+0xa6490's), after `ldr x0, [x22]` at main+0xa65d0 (0x800c65d0), reached once for an actor when
  its delete is accepted (the function has just set bit 16 of actor+0x30 and found it clear; a refused or repeated request
  never gets there): hos_netplay_mobs_delete(x19 the actor, x20 the reason), so the walk tells an enemy its game deleted
  (gone) from one only off its list a moment (away).

The supported build alone (its build id); each hook's words are checked, and one whose words differ is left out. Not here
(Squadala has them; host/netplay_mobs_sync.c says what waits on them): the create request (C, main+0x372a94), the shoot code
(X, main+0xc16d24), the kill count's wrap (K), and the Life step's three (S its damage sum, P its stops, R its revive: in
f_804bd8c0, whose text nx2/oot_patches.py's patch_life and patch_damage already edit at its two compare-and-swaps; they come
with the Life step's own rules, its table of hits given and kept deaths: until then a hit the game refuses as a replay is
lost, and a copy its owner saw die and that does not take the killing replay is deleted after the grace).
"""

MAIN = 0x80020000   # (main's base in this image: nx2/eden_image.py)
BUILD_ID = "e0f3ccfaf50065ae4ea01eb5aeb13b1a45da3348"   # (the supported build: nx2/oot_patches.py LIFE_BUILD_ID)

HOLD_TEXT = ("{ extern uint32_t hos_netplay_mobs_hold(uint64_t component, uint32_t bits); "
             "const uint32_t np_was = (uint32_t)c->x[0], np_now = hos_netplay_mobs_hold(c->x[21], np_was); "
             "if (np_now != np_was) c->x[0] = np_now; }   /* (nx2/oot_enemies.py: NetPlay's brain hold) */")
DELETE_TEXT = ("{ extern void hos_netplay_mobs_delete(uint64_t actor, uint64_t reason); "
               "hos_netplay_mobs_delete(c->x[19], c->x[20]); }   /* (nx2/oot_enemies.py: NetPlay's delete request) */")

# (a name, the main offset the C goes after, the words checked: (main offset, the instruction word), and the C)
HOOKS = (
    ("brain hold", 0x369dfc,
     ((0x369df8, 0xd63f0100),    # blr x8: the BSA component's calc bits into w0
      (0x369dfc, 0x79418aa8)),   # ldrh w8, [x21, #0xc4]
     HOLD_TEXT),
    ("delete request", 0xa65d0,
     ((0xa64a0, 0xd503237f),     # pacibsp
      (0xa64bc, 0xaa0003f3),     # mov x19, x0: the actor
      (0xa64c4, 0xaa0103f4),     # mov x20, x1: the reason
      (0xa65c8, 0xb8293108),     # ldset w9, w8, [x8]: bit 16 of actor+0x30, "delete asked"
      (0xa65cc, 0x37800128),     # tbnz w8, #0x10: it was set already
      (0xa65d0, 0xf94002c0),     # ldr x0, [x22]
      (0xa65d4, 0xaa1303e1)),    # mov x1, x19
     DELETE_TEXT),
)


def _word(img, pc):
    try:
        return img.word(pc)
    except Exception:
        return None


def install(lifter, img, build_id):
    """The hooks into lifter.after, after what is there; each left out when the build or one of its words differs. Returns how
    many went in"""
    if build_id != BUILD_ID:
        print("netplay enemies: build %s is not %s: no hooks" % (build_id or "?", BUILD_ID))
        return 0
    n = 0
    for name, site, words, text in HOOKS:
        bad = next(((off, want, _word(img, MAIN + off)) for off, want in words if _word(img, MAIN + off) != want), None)
        if bad:
            off, want, have = bad
            print("netplay enemies: %s: main+%#x holds %s, not %08x: left out" % (
                name, off, "?" if have is None else "%08x" % have, want))
            continue
        pc = MAIN + site
        lifter.after[pc] = (lifter.after[pc] + "\n" if pc in lifter.after else "") + text
        n += 1
    print("netplay enemies: %d of %d hooks (the brain hold, the delete request)" % (n, len(HOOKS)))
    return n
