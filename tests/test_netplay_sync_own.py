"""NetPlay's save sync keeps each player's own the flags that say where ONE player is in a dungeon or a boss fight, or what ONE
player's try did (scripts/netplay/sync_list.py PER_PLAYER; no game).

Squadala's co-op mod for this game found them (lichii/hook/coop_dungeon.cpp): shared, a boss room's ShutIn locked both players
out of the Deku Tree's boss room (its issue 148), one player's failed try reached another mid-try (issue 149), and the flags a
room graph sets by where its Link stands moved another player's events. The side a player came into a map from (the lab,
12-10): shared, a joiner's was taken back after each map load, and Death Mountain Trail's logic deleted its Tektites. Here:
  - every PER_PLAYER name is a flag of this game's GameDataList that the save sync shared before (GAME: their murmur3 hashes as
    the build's sync.bin of v0.9.3.1's NetPlay branch listed them, so a misspelt name fails), and none is there twice;
  - personal() leaves them out with PERSONAL's, and main() shares only what is not in it;
  - the boss beaten, the heart container and a boss door's lock opened are not among them (they stay shared).

python -I -B tests/test_netplay_sync_own.py
"""
import ast
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "scripts" / "netplay" / "sync_list.py"
sys.path[:0] = [str(ROOT / "scripts" / "text_tweak")]
import ctrlguide  # noqa: E402  (the game's murmur3 of a name, as sync_list.py hashes)

# (the 46 flags' hashes as this game's GameDataList has them: each was in the shared list of the NetPlay build's sync.bin; the
# last 4, the arrival flags, in 7dca4b8's)
GAME = {0xe44433dc, 0x88b1b922, 0xf0adbc2e, 0x3822d87a, 0x8046b089, 0x0d94327f, 0xf0368aad, 0x55e67eba, 0x92ac81e8, 0x0e86f3db,
        0xe5ba1fc5, 0xaa70c440, 0xece4e747, 0x7c5d6ee1, 0x5601772d, 0x7d1f6539, 0x6aaaf7d2, 0xbfe66553, 0xef8de0e5, 0xfe3d998c,
        0xf99477ee, 0xc3cf4176, 0xd0440e02, 0xafd95a4a, 0x3d1102e5, 0xe27b79a0, 0x645bf023, 0x89758470, 0x2ea866dc, 0x9121e5ba,
        0x58b66e09, 0x1632014b, 0x833295b6, 0xc0f55710, 0x2f3bb3de, 0x111201d5, 0x29a8b765, 0x7aa5d6b6, 0xa985764e, 0x469d27f2,
        0x26454f8d, 0x1e507a76,
        0xd1130b6e, 0x2e7c6270, 0xa31de6ca, 0x4856df54}
STAY_SHARED = ("InsideTheDekuTree_Boss_Defeat", "ForestTemple_BossRoom_LockOpne")

failures = []


def check(ok, what):
    if not ok:
        failures.append(what)
        print("FAIL:", what)


def tuple_of(tree, name):
    for node in tree.body:
        if isinstance(node, ast.Assign) and getattr(node.targets[0], "id", "") == name:
            return ast.literal_eval(node.value)
    return None


def main():
    src = SCRIPT.read_text(encoding="utf-8")
    tree = ast.parse(src)
    names = tuple_of(tree, "PER_PLAYER")
    check(names is not None, "sync_list.py has no PER_PLAYER")
    if names is None:
        raise SystemExit(1)
    check(len(names) == len(set(names)), "a PER_PLAYER name is there twice")
    hashes = {ctrlguide.murmur3(n.encode()) for n in names}
    for n in names:
        check(ctrlguide.murmur3(n.encode()) in GAME, "%s is not a flag of this game's list (misspelt?)" % n)
    check(hashes == GAME, "PER_PLAYER and the game's flags found differ: %d names, %d hashes" % (len(names), len(GAME)))
    for n in STAY_SHARED:
        check(n not in names, "%s must stay shared" % n)
    personal = src[src.index("def personal():"):src.index("def quests(")]
    check("list(PER_PLAYER)" in personal, "personal() does not leave PER_PLAYER out")
    check('int(e["Hash"]) not in own' in src[src.index("def main():"):], "main() shares the player's own flags")
    if failures:
        raise SystemExit(1)
    print("PASS: %d flags of where one player is (boss rooms, failed tries, Link's place, the Dark Link rooms, the boat's lift, the side "
          "he came into a map from) "
          "kept each player's own; all in this game's list" % len(names))


if __name__ == "__main__":
    main()
