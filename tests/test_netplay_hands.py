"""NetPlay's puppets hold what their players hold: the sword and shield drawn or put away, the Deku Stick taken out
(host/netplay_puppet.c, host/netplay.c, host/netplay_proto.h; no game).

(Triforce) Measured on a flat run with HOS_NETPLAY_LOOPBACK=1 (the puppet beside Link, given what he sends):
- Link's pieces hang from his bones: a piece's first component has the bone's index in the top half of +0x138 and the
  piece's 3x4 placement from it at +0x140. Drawn, the sword and the shield hang from his hands' bones; put away, from his back's.
  His EquipmentUser moves them from his own actions alone: a puppet playing the same animation kept its sword on its back.
  Written onto a puppet's piece, a bone stays.
- What he takes out (the Deku Stick) sleeps while it is put away (its slot's number -1) and is woken in his hand: the game's
  sleep (0x800b9230: the actor, a reason's index; the EquipmentUser's is 0) and wake (0x800b4f30: the actor, the reasons'
  bits, its place). A stick made on a puppet with the equip call sleeps at once, as Link's does.
- What he aims (slot 3: the Slingshot, the Bow, the Hookshot; equip kind 5) is held through another component (comps +0x180).
  The Slingshot's update (f_82deee60) and the Hookshot's component's frame (f_82e57c30, f_82e57cb0, f_82e57eb0, f_82e58080,
  f_82e58600) read their owner's player component (its comps +0x358), which a puppet has not, with no check: made on a puppet,
  they faulted in their first update. The Bow's does not. The Slingshot's frame step after its update (f_82def230) reads its
  owner's AS (comps +0x40), which a puppet has not had since 7dca4b8: every other game faulted there (reading 0x18) once a
  child Link took out his Slingshot (two PCs, 12-10).
- The game undoes a puppet's hung pieces each frame (HOS_WATCH, lab): a piece's attach component (f_802370a0) places a piece
  as put away (the sword's placement on the back, whatever bone it hangs from) unless its owner's own actions hold it, and the
  EquipmentUser's item component (f_8023b950) puts what its EquipmentUser does not hold back to sleep (the game's sleep, reason 0).
  Neither happens to Link's pieces.

So each awake piece of the hand slots goes with the appearance (NP_APPEAR_HANDS: its bone, its placement only when it is not
unturned at that bone, the name of what was taken out), 4 times a second as the gear, and is put on the puppet as it comes: the
sword and shield hung from the same bones the same way, the placing frame above left undone for them; what was taken out made
and held as the game holds Link's (its hold component, comps +0x458, or +0x180 for what is aimed: +0x98 bits 0 and 1, +0x9c 1;
its slot's record in the EquipmentUser +0xa0 without bit 11), so the EquipmentUser hangs it in the hand itself and its item
component leaves it awake, then hung from its player's bone (the hammer hangs from the other hand); let go and asleep when its
player puts it away (nx2/oot_patches.py: f_802370a0's head asks host/netplay_puppet.c). While an aimed weapon's owner has no
player component (a puppet), the Slingshot's update takes the game's own path for an owner with no item in use (f_82df1720), its
frame step after it (f_82def230) is not run, and
the Hookshot's frame is not run (their heads ask host/netplay_puppet.c). The appearance goes at once when the game's thread read
a change and none went in the last quarter second (still at most 4 a second): a drawn sword is not half a second late.

This reads the source:
- read_hands reads the hand slots through slot_actor, awake pieces alone (state 4), the bone from +0x138's top half, the
  placement from +0x140 only when not unturned, a name only for what was taken out (not the sword's 0, the shield's 4), never
  past its buffer; it is read with the gear, by the clock, out of the pause menu and not while Link's EquipmentUser dresses;
- apply_hands puts to sleep (SLEEP_FN, reason 0) only what was taken out, never the sword or the shield; wakes with WAKE_FN;
  makes only through hand_make (slot 1 kind 1, slot 3 kind 5), 3 tries a second apart; writes the sword's and shield's bone and
  placement; holds and lets go what was taken out through hold (the game's own fields, at hold_comp: +0x180 for slot 3);
- a puppet's hands are put on when a new appearance came or a quarter second on, and only from a player whose build sends
  them (an older build's puppets keep theirs as made);
- the sword and shield a puppet's player holds are kept (placed) and the hook asks about them by the component's piece, taken
  only while still that puppet's piece in that hand slot (a piece the game deleted since is not); the game's sleep is not
  hooked; a puppet that goes, a new map or a deleted puppet lets go (went); nx2/oot_patches.py has the hooks in NETPLAY_HOOKS
  and checks their count;
- the aimed weapons' hooks ask for the owner as the game does (OWNER_FN) and act only when it has no player component, and only
  while a puppet is LIVE;
- netplay_proto.h has the section's kind 2 and its size; netplay.c reads it into the player (a new appearance clears it),
  sends it after the gear with the sections' count, sets the appearance dirty only when ours changed, and never sends two
  appearances less than a quarter second apart.

    python -I -B tests/test_netplay_hands.py
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def check(ok, why):
    if not ok:
        raise SystemExit("FAIL: " + why)


def block(text, head):
    check(head in text, "no " + head.rstrip(" {"))
    start = text.index(head)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def main():
    src = (ROOT / "host" / "netplay_puppet.c").read_text(encoding="utf-8")
    net = (ROOT / "host" / "netplay.c").read_text(encoding="utf-8")
    proto = (ROOT / "host" / "netplay_proto.h").read_text(encoding="utf-8")

    check(re.search(r"#define SLEEP_FN 0x800b9230ULL", src) and re.search(r"#define WAKE_FN 0x800b4f30ULL", src),
          "the game's sleep and wake are not named")
    slots = re.search(r"static const uint8_t hand_slots\[\] = \{([^}]*)\};", src)
    check(slots and [int(x) for x in slots.group(1).split(",")] == [0, 1, 2, 3, 4, 5, 6, 7], "the hand slots are not 0 to 7")
    hi = block(src, "static int hand_item(int slot) {")
    check("slot != 0 && slot != 4" in hi, "the sword or the shield is taken for what is taken out")
    hm = block(src, "static int hand_make(int slot) {")
    check("slot == 1 ? 1 : slot == 3 ? 5 : -1" in hm,
          "a puppet is made other than slot 1's pieces (kind 1: the Deku Stick, the hammer) and slot 3's (kind 5: what is aimed)")
    hc = block(src, "static uint64_t hold_comp(uint64_t a, int slot) {")
    check("slot == 3 ? 0x180 : 0x458" in hc, "what is aimed is not held through its own component (comps +0x180)")

    rh = block(src, "static size_t read_hands(uint64_t actor, uint8_t *out, size_t cap) {")
    check("slot_actor(eu, k)" in rh and "ld32(a + 0x2c) != 4" in rh, "read_hands does not read awake pieces through slot_actor")
    check("ld32(bind) >> 16" in rh and "GP(bind + 8)" in rh, "read_hands does not read the bone and the placement")
    check("fabsf(m[j] - unturned[j])" in rh and "(moved ? 24 : 0)" in rh, "the placement is sent when unturned")
    check("if (hand_item(k)) row_name(a, name);" in rh, "a name goes for the sword or the shield")
    check("> cap) break;" in rh, "read_hands may write past its buffer")
    check(block(src, "static uint64_t bind_of(uint64_t a) {").count("0x138") >= 1, "bind_of does not read +0x138")

    hp = block(src, "static int hands_parse(const uint8_t *b, size_t n, HandWant w[24]) {")
    check(hp.count("> n) return 0;") >= 3 and "if (k < 24)" in hp, "hands_parse reads past the section")

    ah = block(src, "static void apply_hands(Ctx *c, Slot *s, int id, const uint8_t *b, size_t n) {")
    sleep = ah.index("SLEEP_FN")
    item_part = ah[ah.index("if (!item) {"):]
    check("call5(c, SLEEP_FN, a, 0, 0, 0, 0)" in item_part and "continue;" in ah[ah.index("if (!item) {"):sleep],
          "apply_hands may put the sword or the shield to sleep, or not with the EquipmentUser's reason")
    check("wake(c, s, a, why)" in ah and "call5(c, WAKE_FN" in block(src, "static void wake(Ctx *c, Slot *s, uint64_t a, uint32_t why) {"),
          "a piece is not woken with the game's wake")
    check("hand_make(k)" in ah and "s->hand_tries[k] >= 3" in ah and "now - s->hand_at[k] < 1000000000LL" in ah and "EQUIP_FN" in ah,
          "what is taken out is not made through hand_make, 3 tries a second apart")
    check("(uint32_t)bone << 16" in ah and "memcpy(GP(bind + 8), h->m" in ah and ah.count("(uint32_t)bone << 16") == 3 and
          ah.count("hos_netplay_skel_bone(id, h->bone)") == 3,
          "the bones and placements are not written (the sword's and shield's, an item's after the game hung it, the Ocarina's), each "
          "bone their rig's mapped to the puppet's own (host/netplay_skel.c hos_netplay_skel_bone)")
    check("hold(eu, k, a, 1);" in ah and "hold(eu, k, a, 0);" in ah, "what is taken out is not held, or let go, as the game holds Link's")
    hd = block(src, "static void hold(uint64_t eu, int k, uint64_t a, int on) {")
    check("hold_comp(a, k)" in hd and "eu + 0x4b0 + 0xa8 * (uint64_t)k + 0xa0" in hd, "hold does not read the item's hold component and slot record")
    check("f | 3" in hd and "on ? 1 : 2" in hd and "r & ~0x800u : r | 0x800u" in hd, "hold does not write held (3, 1) and put away (bit 11) as the game does")

    # (the Ocarina, slot 16: sent while awake with its bone and placement, no name; a puppet's woken, hung and kept as hung, put to
    # sleep again only once its player's build has sent one (an older build's hands never name it))
    check("#define OCARINA_SLOT 16" in src and "slot_actor(eu, OCARINA_SLOT)" in rh and "out[n++] = OCARINA_SLOT" in rh and
          "n + 4 + 24 <= cap" in rh, "read_hands does not send the Ocarina, or may write past its buffer")
    oc = ah[ah.index("const HandWant *h = &w[OCARINA_SLOT];"):]
    check("wake(c, s, a, why)" in oc and "call5(c, SLEEP_FN, a, 0, 0, 0, 0)" in oc and "s->oc_sent" in oc and
          "__atomic_store_n(&placed[id][OCARINA_SLOT]" in oc, "a puppet's Ocarina is not woken, hung, kept and put to sleep as its player's")
    check("static volatile uint64_t placed[SLOTS][24];" in src, "the placed table has no room for the Ocarina's slot")
    ph = block(src, "static void put_hands(Ctx *c, Slot *s, int id, const uint8_t *b, size_t n, uint32_t seq) {")
    check("seq == s->hands_seq && now - s->hands_at < GEAR_PERIOD_NS" in ph, "a puppet's hands are not put on by appearance and clock")

    # (the game's own frame would undo them: a puppet's sword and shield are left as hung)
    check("__atomic_store_n(&placed[id][k], h->on && same && !item && bind ? a : 0, __ATOMIC_RELAXED);" in ah,
          "apply_hands does not keep the sword and shield it hung")
    check("(!item || !strcmp(name, h->name))" in ah, "a piece other than the one its player holds is kept")
    ps = block(src, "int hos_netplay_place_skip(Ctx *c) {")
    check("in_table(placed, ld64(comp + 0x18))" in ps, "the placing hook does not ask about the component's piece")
    it = block(src, "static int in_table(volatile uint64_t (*t)[24], uint64_t a) {")
    check("live_actor[i]" in it and "slot_actor(eu, k) == a" in it,
          "a placed entry is taken without checking it is still that puppet's piece (one the game deleted since)")
    check("__atomic_store_n(&live_actor[i], s->actor, __ATOMIC_RELAXED);" in block(src, "static void poll_asked(Ctx *c, Slot *s, int i) {"),
          "a puppet made is not kept for the hooks")
    wt = block(src, "static void went(int i) {")
    check("let_go(i);" in wt and "__atomic_store_n(&live_actor[i], 0, __ATOMIC_RELAXED);" in wt, "a puppet that went is still kept for the hooks")
    check("hos_netplay_sleep_skip" not in src, "the game's sleep is hooked: the held state keeps what is taken out awake")
    check(block(src, "static void drop(Ctx *c, Slot *s, int i, const char *why) {").count("went(i)") == 1,
          "a puppet that goes keeps its pieces held")
    fr = block(src, "void hos_netplay_frame(Ctx *c) {")
    check("slots[i].actor = 0, went(i);" in fr and "s->actor = 0, went(i);" in fr, "a new map or a deleted puppet keeps pieces held")

    # (what is aimed: the hooks act only for an owner with no player component, found as the game finds it)
    check(re.search(r"#define OWNER_FN 0x809575f0ULL", src), "the game's owner lookup is not named")
    npl = block(src, "static int no_player(Ctx *c, uint64_t link, uint64_t x1) {")
    check("live_actor[i]" in npl and "return 0;" in npl and "call5(c, OWNER_FN, link, x1, 1, 0, 0)" in npl and "ld64(cp + 0x358)" in npl,
          "no_player does not ask for the owner as the game does, or acts with no puppet, or not by the player component")
    check("no_player(c, comp + 0x20, ld64(comp + 0x18))" in block(src, "int hos_netplay_sling_skip(Ctx *c) {"),
          "the Slingshot's hook does not ask about its owner")
    hk = block(src, "int hos_netplay_hookshot_skip(Ctx *c) {")
    check("ld64(cp + 0x1d8)" in hk and "no_player(c, lc + 0x20, 0)" in hk, "the Hookshot's hook does not ask about its owner")
    patches = (ROOT / "nx2" / "oot_patches.py").read_text(encoding="utf-8")
    check('PLACE_HEAD = "void f_802370a0(Ctx *__restrict A64_NOESC c) {\\n"' in patches and "hos_netplay_place_skip(c)" in patches,
          "nx2/oot_patches.py has no hook on f_802370a0")
    check('SLING_HEAD = "void f_82deee60(Ctx *__restrict A64_NOESC c) {\\n"' in patches and
          "if (hos_netplay_sling_skip(c)) { f_82df1720(c); return; }" in patches, "nx2/oot_patches.py has no hook on the Slingshot's update")
    # (the Slingshot's frame step after its update, f_82def230: reads its owner's AS with no check; a puppet has none since 7dca4b8,
    # and every other game faulted once a child Link took out his Slingshot)
    check('SLING_STEP_HEAD = "void f_82def230(Ctx *__restrict A64_NOESC c) {\\n"' in patches and
          'SLING_STEP_CALL = "    if (hos_netplay_sling_skip(c)) return;' in patches,
          "nx2/oot_patches.py has no hook on the Slingshot's frame step f_82def230 (a puppet's Slingshot faults there)")
    hh = re.search(r"HOOKSHOT_HEADS = tuple\(.*?for a in \(([^)]*)\)\)", patches, re.S)
    check(hh and [int(x, 16) for x in hh.group(1).replace("\n", " ").split(",")] == [0x82e57c30, 0x82e57cb0, 0x82e57eb0, 0x82e58080, 0x82e58600]
          and "if (hos_netplay_hookshot_skip(c)) { c->x[0] = 0; return; }" in patches, "nx2/oot_patches.py lacks the Hookshot's frame's hooks")
    m = re.search(r"NETPLAY_HOOKS = \((.*?)\)\n\n", patches, re.S)
    check(m and all(h in m.group(1) for h in ("FRAME_HEAD", "EQUIP_HEAD", "PLACE_HEAD", "SLING_HEAD", "SLING_STEP_HEAD", "HOOKSHOT_HEADS"))
          and "f_800b9230" not in patches,
          "NETPLAY_HOOKS lacks the frame's, the equip's, the placing's or the aimed weapons', or hooks the game's sleep")
    check("frame_sites != len(NETPLAY_HOOKS)" in patches, "the NetPlay hooks' count is not checked against NETPLAY_HOOKS")

    frame = block(src, "void hos_netplay_frame(Ctx *c) {")
    at = frame.index("static int64_t gear_read_at")
    scan = frame[at:frame.index("for (int i = 0; i < SLOTS; i++)", at)]
    check("now - gear_read_at >= GEAR_PERIOD_NS && !oot_paused()" in scan and "dressing(me)" in scan,
          "our hands are not read by the clock, out of the pause menu, not while dressing")
    check("read_hands(me, hands, sizeof hands)" in scan and "hos_netplay_hands_local(hands, hands_n)" in scan,
          "our hands are not read with the gear and given to netplay.c")
    check("put_hands(c, s, i, hands, hands_n, hands_seq)" in frame, "the loopback's puppets do not hold what Link holds (each by its own slot)")
    check(re.search(r"const size_t hn = hos_netplay_peer_hands\(i, hb, sizeof hb, &seq\);[^\n]*\n\s*if \(hn\) put_hands", frame),
          "a player's puppet is given hands from a build that sends none")

    check(re.search(r"enum \{ NP_APPEAR_GEAR = 1, NP_APPEAR_HANDS = 2[,}]", proto) and re.search(r"#define NP_HANDS_MAX \d+", proto),
          "netplay_proto.h has no NP_APPEAR_HANDS section or its size")
    check("e->hands_n = 0" in net and "kind == NP_APPEAR_HANDS && len >= 1 && len <= NP_HANDS_MAX" in net,
          "netplay.c does not read the hands section (each appearance afresh)")
    check("ap[len++] = NP_APPEAR_HANDS" in net and "(uint8_t)(1 + with_hands + with_look)" in net, "netplay.c does not send the hands section")
    check("ap[len++] = NP_APPEAR_LOOK" in net and "kind == NP_APPEAR_LOOK" in net and "e->hero[0] = 0" in net,
          "netplay.c does not send or read the look section (the character a player plays: host/netplay_chars.c)")
    gl = block(net, "void hos_netplay_gear_local(const char g[][64], int kinds) {")
    hl = block(net, "void hos_netplay_hands_local(const uint8_t *body, size_t n) {")
    check("if (memcmp(gear_local, now, sizeof now))" in gl and "appear_dirty" in gl, "our gear marks the appearance dirty unchanged")
    check("memcmp(hands_local, body, n)" in hl and "appear_dirty" in hl, "our hands mark the appearance dirty unchanged")
    m = re.search(r"if \(alive && sc && \(now >= next_appear \|\| \(InterlockedCompareExchange\(&appear_dirty, 0, 0\) && "
                  r"now - appear_at >= (\d+)LL\)\)\) \{.*?next_appear = now \+ (\d+)LL;", net, re.S)
    check(m and int(m.group(1)) == 250000000 and int(m.group(2)) == 250000000,
          "the appearance may go less than a quarter second after the last")
    check("appear_at = now;" in net, "the last appearance's time is not kept")
    print("netplay hands: ok")


if __name__ == "__main__":
    sys.exit(main())
