"""The Talk ring's labels where the controls move a face button (nx2/prompt_assets.py ring_entries), with no game file: a
made-up DoCommand_00 as ring_entries reads it.

- Every Switch button's label (T_Guide?_00, the fourth child of its big button) at every place on the ring (every Layout
  preset's, and any Custom controls) hangs as that place's own label does: its anchor byte (the record's +0x39) and its text's
  alignment (three words at +0x70 of its entry in the layout's text-pane table). The Switch's west button (Y) hangs its label
  to the left, right-aligned; the others to the right, left-aligned. Before, a label moved kept its own: with "Xbox / PC",
  Switch Y moves to the top and kept the west's left-hanging label, Ganon's "Finish" on the button's icon ("Fi(Y)n").
- A short or damaged copy (cut inside the panes, or a text entry past the layout) is no layout known (None), not an error
  and not a run past the file.

    python -I -B tests/test_prompt_ring_labels.py
"""
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "nx2"))
import prompt_assets as P  # noqa: E402

# the made-up layout's text panes' table, and each label's entry (its index in that table at its record's +0x42)
TEXT_TABLE = 0x2800
TEXT_ENTRIES = 0x2900
TEXT_ENTRY = 0x100
PLACES = list(P.RING_PLACES)


def pane(k):
    return 0x968 + k * 0x44 - 0x28


def check(cond, what):
    if not cond:
        raise SystemExit("FAIL: " + what)


def hangs(group):
    """how a label hangs in the made-up layout, as the game's: (its anchor byte, its text's alignment words)"""
    return (0x59, (2, 1, 2)) if group == "y" else (0x49, (0, 1, 0))


def do_command():
    """a made-up DoCommand_00: the four groups' bases 320 by 320, each big button's label hanging as the game's"""
    b = bytearray(b"BFFH\0DoCommand_00\0RootPane\0")
    b += bytes(0x3000 - len(b))
    struct.pack_into("<Q", b, P.RING_TEXTS, TEXT_TABLE)
    for i, (group, (base, _, btn)) in enumerate(P.RING_GROUPS.items()):
        struct.pack_into("<2f", b, pane(base) + 0x2c, 320.0, 320.0)
        anchor, align = hangs(group)
        label = pane(btn + P.RING_LABEL)
        b[label + P.RING_ANCHOR] = anchor
        struct.pack_into("<H", b, label + P.RING_KIND_INDEX, i)
        entry = TEXT_ENTRIES + i * TEXT_ENTRY
        struct.pack_into("<Q", b, TEXT_TABLE + 8 * i, entry)
        struct.pack_into("<3I", b, entry + P.RING_TEXT_ALIGN, *align)
    return bytes(b)


def main():
    base = do_command()
    entries = P.ring_entries(base)
    check(entries is not None, "the made-up layout is not known")
    for gi, (group, (_, _, btn)) in enumerate(P.RING_GROUPS.items()):
        for place in range(4):
            lay = bytearray(base)
            mine = [e for e in entries if e[0] == P.SW[group] and e[1] == e[0] and e[2] == place]
            check(len(mine) == 1, f"Switch {group} at place {place}: {len(mine)} entries")
            for off, data in mine[0][3]:
                check(off + len(data) <= len(lay), f"Switch {group} at place {place}: a run past the layout")
                lay[off:off + len(data)] = data
            align = struct.unpack_from("<3I", lay, TEXT_ENTRIES + gi * TEXT_ENTRY + P.RING_TEXT_ALIGN)
            want = hangs(P.RING_AT[PLACES[place]])
            got = (lay[pane(btn + P.RING_LABEL) + P.RING_ANCHOR], align)
            check(got == want, f"Switch {group}'s label at place {place} ({PLACES[place]}) hangs {got}, the place's is {want} "
                               "(Ganon's \"Finish\" on Y at the top: not over the icon, not away from its bar)")

    short = do_command()[:pane(42 + P.RING_LABEL)]   # (cut after the bases, before the last button's children)
    check(P.ring_entries(short) is None, "a copy that ends inside the panes is known")
    far = bytearray(do_command())   # (a label's text entry far past the layout)
    struct.pack_into("<Q", far, TEXT_TABLE, (1 << 64) - 5)
    check(P.ring_entries(bytes(far)) is None, "a text entry past the layout is known")
    print("ok: every label at every place on the Talk ring hangs as that place's; a short or damaged layout is none known")


if __name__ == "__main__":
    main()
