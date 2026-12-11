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
- The Life component's step (main+0x49d8c0, f_804bd8c0: x19 the Life, its life [[x19 + 0x1c10] + 8]), as Squadala's patch
  0007 hooks it (hookshot/patches/0007-coop-actor-events.patch: LIFE_STEP, LIFE_STOPS, LIFE_REVIVE), for a boss's copy
  (host/netplay_mobs_hooks.c keeps which Life components are copies, held or let die):
  - S, after `add w9, w10, w9` at main+0x49dcb0 (0x804bdcb0), w9 the damage dealt to it this frame, before it is stored at
    +0x1cb0 and taken off: hos_netplay_mobs_life_step may change it (a copy held at 1 or more, what it held back sent to its
    owner as our hit; a copy whose owner's died given its death);
  - P, after `bic w9, w9, w9, asr #31` at main+0x49dcbc (0x804bdcbc), w10 how many life stops the list at +0x60 holds (the
    next `cbnz w10` cuts the sum at each): hos_netplay_mobs_life_stops answering 1 clears w10, so the owner's death goes past
    the copy's own stops (its owner's game judged it with its own);
  - R, after `add x0, x19, x8` at main+0x49ed0c (0x804bed0c), the argument of the revive check main+0x49d6b0 that life at 0
    asks (Gohma's answers 1 outside her stun): hos_netplay_mobs_life_revive answering 1 goes on at main+0x49dd18 with w0 0,
    where `b.lt` goes when the check answers 0, so that death stays. Its `goto` needs main+0x49dd18 a label of the same
    lifted function: R is left out when one of its addresses is an entry of its own (the lifter would end the function
    there).

The supported build alone (its build id); each hook's words are checked, and one whose words differ is left out. Not here
(Squadala has them; host/netplay_mobs_sync.c says what waits on them): the create request (C, main+0x372a94), the shoot code
(X, main+0xc16d24) and the kill count's wrap (K).
"""

MAIN = 0x80020000   # (main's base in this image: nx2/eden_image.py)
BUILD_ID = "e0f3ccfaf50065ae4ea01eb5aeb13b1a45da3348"   # (the supported build: nx2/oot_patches.py LIFE_BUILD_ID)

HOLD_TEXT = ("{ extern uint32_t hos_netplay_mobs_hold(uint64_t component, uint32_t bits); "
             "const uint32_t np_was = (uint32_t)c->x[0], np_now = hos_netplay_mobs_hold(c->x[21], np_was); "
             "if (np_now != np_was) c->x[0] = np_now; }   /* (nx2/oot_enemies.py: NetPlay's brain hold) */")
DELETE_TEXT = ("{ extern void hos_netplay_mobs_delete(uint64_t actor, uint64_t reason); "
               "hos_netplay_mobs_delete(c->x[19], c->x[20]); }   /* (nx2/oot_enemies.py: NetPlay's delete request) */")
# (the life a Life step reads: [[x19 + 0x1c10] + 8], as nx2/oot_patches.py's guards find it; 0 with no value)
LIFE_NOW = "const uint64_t np_v = recomp_load64(c, c->x[19] + 7184); const int32_t np_life = np_v ? (int32_t)recomp_load32(c, np_v + 8) : 0; "
LIFE_STEP_TEXT = ("{ extern int32_t hos_netplay_mobs_life_step(uint64_t life, int32_t now, int32_t sum); " + LIFE_NOW +
                  "c->x[9] = (uint32_t)hos_netplay_mobs_life_step(c->x[19], np_life, (int32_t)(uint32_t)c->x[9]); }   "
                  "/* (nx2/oot_enemies.py: NetPlay's Life step, S) */")
LIFE_STOPS_TEXT = ("{ extern int hos_netplay_mobs_life_stops(uint64_t life, int32_t now, int32_t sum); " + LIFE_NOW +
                   "if (hos_netplay_mobs_life_stops(c->x[19], np_life, (int32_t)(uint32_t)c->x[9])) c->x[10] = 0; }   "
                   "/* (nx2/oot_enemies.py: NetPlay's Life step, P: past its stops) */")
LIFE_REVIVE_TEXT = ("{ extern int hos_netplay_mobs_life_revive(uint64_t life); "
                    "if (hos_netplay_mobs_life_revive(c->x[19])) { c->x[0] = 0; goto L_804bdd18; } }   "
                    "/* (nx2/oot_enemies.py: NetPlay's Life step, R: no revive) */")
# (R's goto: the addresses that must stay inside the Life step's lifted function, none an entry of its own)
REVIVE_INSIDE = (0x49dd14, 0x49dd18, 0x49ed04, 0x49ed08, 0x49ed0c, 0x49ed10, 0x49ed14, 0x49ed18)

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
    ("life step", 0x49dcb0,
     ((0x49dcac, 0x0b0b014a),    # add w10, w10, w11
      (0x49dcb0, 0x0b090149),    # add w9, w10, w9: the frame's damage sum
      (0x49dcb4, 0xb940726a),    # ldr w10, [x19, #0x70]
      (0x49dcb8, 0xb91cb269)),   # str w9, [x19, #0x1cb0]
     LIFE_STEP_TEXT),
    ("life stops", 0x49dcbc,
     ((0x49dcb4, 0xb940726a),    # ldr w10, [x19, #0x70]: how many life stops
      (0x49dcbc, 0x0aa97d29),    # bic w9, w9, w9, asr #31
      (0x49dcc0, 0x35006eaa)),   # cbnz w10, main+0x49ea94: the stops
     LIFE_STOPS_TEXT),
    ("life revive", 0x49ed0c,
     ((0x49dd0c, 0xb9400908),    # ldr w8, [x8, #8]: life after the step
      (0x49dd14, 0x54007f8d),    # b.le main+0x49ed04: at 0, to the revive check
      (0x49dd18, 0xb95d1e68),    # ldr w8, [x19, #0x1d1c]: where no revive goes on
      (0x49ed04, 0x52831808),    # mov w8, #0x18c0
      (0x49ed0c, 0x8b080260),    # add x0, x19, x8: the revive check's argument
      (0x49ed10, 0x97fffa68),    # bl main+0x49d6b0: the revive check
      (0x49ed14, 0x7100041f),    # cmp w0, #1
      (0x49ed18, 0x54ff800b)),   # b.lt main+0x49dd18: nothing to give back
     LIFE_REVIVE_TEXT),
)


def _word(img, pc):
    try:
        return img.word(pc)
    except Exception:
        return None


def install(lifter, img, build_id):
    """The hooks into lifter.after, after what is there; each left out when the build or one of its words differs (R also when
    one of its addresses is an entry of its own). Returns how many went in"""
    if build_id != BUILD_ID:
        print("netplay enemies: build %s is not %s: no hooks" % (build_id or "?", BUILD_ID))
        return 0
    entries = getattr(lifter, "entries", None) or ()
    n = 0
    for name, site, words, text in HOOKS:
        bad = next(((off, want, _word(img, MAIN + off)) for off, want in words if _word(img, MAIN + off) != want), None)
        if bad:
            off, want, have = bad
            print("netplay enemies: %s: main+%#x holds %s, not %08x: left out" % (
                name, off, "?" if have is None else "%08x" % have, want))
            continue
        if text is LIFE_REVIVE_TEXT:
            cut = next((off for off in REVIVE_INSIDE if MAIN + off in entries), None)
            if cut is not None:
                print("netplay enemies: %s: main+%#x is an entry of its own (its goto would leave the function): left out" % (name, cut))
                continue
        pc = MAIN + site
        lifter.after[pc] = (lifter.after[pc] + "\n" if pc in lifter.after else "") + text
        n += 1
    print("netplay enemies: %d of %d hooks (the brain hold, the delete request, the Life step's S, P and R)" % (n, len(HOOKS)))
    return n
