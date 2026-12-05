"""NetPlay's puppets wear what their players wear, and take it off again (host/netplay_puppet.c; no game).

(Triforce) The owner: "the echo gem isn't visible, and the mask and lens also isn't toggling back off". Measured on a flat
run with HOS_NETPLAY_LOOPBACK=1 (the puppet beside Link wearing what he sends):
- the game keeps a mask, the Lens of Truth or boots taken off in Link's slot, alive and hidden: only the worn flag beside
  their PlayerStatus member goes (host/radial_menu_game.c WORN_HEAD, WORN_BOOT), so they were sent as worn for ever;
- an emptied EquipmentUser slot keeps its old holder's address, where a holder made later for another piece may be: read
  without the slot's holder number (+0x10, -1 none) against the holder's (+0x48), as the game's own take-off reads it, that
  piece was sent in the wrong slot (a sword as the Stone of Agony) and taken off the puppet every 10 frames;
- the head's take-off (index 0) first puts the hair back, which reads a component of Link's a puppet has not and faults
  (a crash, seen); any index from 13 is the head's slot with no hair to put back;
- the Stone of Agony's actors (Armor_Child_AgonyStone, Armor_Adult_AgonyStone) read as the pouch's item, Item_AgonyStone:
  asked for by that name, a puppet's equip waits for ever (its request never ends), so the gem never showed;
- the pouch's dressing takes the sheath out of its slot for a moment whenever a mask or boots go on.

This reads the source:
- slot_actor checks the slot's number, the holder's number and the actor's state as the game does; read_gear reads every
  slot through it, and our own Link's head piece and boots only while their worn bits are set (hos_oot_worn_bits);
- the take-off never passes the head's index 0, and nothing calls the hair's function (0x804d8240);
- each kind sent from the slots 8 to 20 is taken off by its slot (UNEQUIP index in 0..12, the head's 13), boots included,
  not before the piece has been off 0.4 s;
- the stone is asked for by its age's actor.

    python -I -B tests/test_netplay_gear.py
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
    radial = (ROOT / "host" / "radial_menu_game.c").read_text(encoding="utf-8")

    sa = block(src, "static uint64_t slot_actor(uint64_t eu, int k) {")
    check("id == 0xffffffffu" in sa and "ld32(holder + 0x48) != id" in sa, "slot_actor does not check the slot's holder number")
    check("st >= 7 && st <= 11" in sa, "slot_actor does not leave out an actor going away")

    rg = block(src, "static void read_gear(uint64_t actor, char out[GEAR_KINDS][64], int mine) {")
    check("slot_actor(eu, k)" in rg and "holder + 0x40" not in rg, "read_gear reads a slot's holder without its number")
    check("hos_oot_worn_bits()" in rg and "kind == 7 && !(worn & 1)" in rg and "kind == 9 && !(worn & 2)" in rg,
          "read_gear sends our head piece or boots while their worn flags are off")
    check(re.search(r"int hos_oot_worn_bits\(void\) \{\s*return worn_flag\(WORN_HEAD\) \| worn_flag\(WORN_BOOT\) << 1", radial),
          "host/radial_menu_game.c has no hos_oot_worn_bits with the head's bit 1 and the boots' 2")

    frame = block(src, "void hos_netplay_frame(Ctx *c) {")
    check("read_gear(me, g, 1)" in frame, "our own Link's gear is not read with his worn flags")
    ag = block(src, "static void apply_gear(Ctx *c, Slot *s, int id, char (*mine)[64]) {")
    check("read_gear(s->actor, has, 0)" in ag, "a puppet's own gear is read with our worn flags")

    check("0x804d8240" not in src, "the hair's function (it faults on a puppet) is still named")
    m = re.search(r"#define UNEQUIP_HEAD (\d+)", src)
    check(m and int(m.group(1)) >= 13, "the head's take-off index is not one from 13")
    check(ag.count("UNEQUIP_FN") == 1 and "slot == 8 ? UNEQUIP_HEAD : (uint64_t)(slot - 8)" in ag,
          "the take-off is not by the piece's slot, the head's by UNEQUIP_HEAD")
    off = ag.index("call5(c, UNEQUIP_FN")
    check(0 <= ag.index("now - s->off_since[kind] < 400000000LL") < off, "a piece is taken off before it has been off 0.4 s")

    table = re.search(r"static const int8_t slot_kind\[24\] = \{([^}]*)\};", src)
    kinds_m = re.search(r"static const uint8_t kinds\[\] = \{([^}]*)\};", ag)
    check(table and kinds_m, "no slot kind table or kinds list")
    slot_kind = [int(x) for x in table.group(1).split(",")]
    kinds = [int(x) for x in kinds_m.group(1).split(",")]
    check(9 in kinds, "the boots (slot kind 9) are not sent")
    for kind in kinds:
        slot = slot_kind.index(kind) if kind in slot_kind else -1
        check(slot >= 0, "slot kind %d has no slot" % kind)
        if 8 <= slot <= 20:
            index = 13 if slot == 8 else slot - 8
            check(1 <= index <= 13 and (index <= 12 or slot == 8), "slot kind %d's take-off index %d" % (kind, index))
    check(slot_kind.index(15) == 18 and slot_kind.index(7) == 8 and slot_kind.index(9) == 10,
          "the stone, the head's piece or the boots are not in their slots (18, 8, 10)")

    en = block(src, "static const char *equip_name(const char *piece, int child) {")
    check('"Item_AgonyStone"' in en and '"Armor_Child_AgonyStone"' in en and '"Armor_Adult_AgonyStone"' in en,
          "the stone is not asked for by its age's actor")
    check("equip_name(want[kind], s->age)" in ag, "the equip call is not given equip_name's actor")
    check("s->age = child;" in frame, "the loopback's puppet has no age for the stone's actor")
    print("netplay gear: ok")


if __name__ == "__main__":
    sys.exit(main())
