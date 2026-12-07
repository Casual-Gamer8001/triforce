"""NetPlay: the players in a place see each other whatever their age (host/netplay_proto.h np_place, host/netplay.c,
host/netplay_puppet.c, host/netplay_save.c; no game).

The game gives many places a map for each age, and two a map for a changed state (the supported build's 80 maps, by their
names alone: _Child, _Adult, and _Alternative for Kakariko after the fire and Zora's Domain frozen). The server relays a
player's motion only to those in the same scene, and a scene was a map's: a child in HyruleField_Child never saw an adult
in HyruleField_Adult. A scene is now a place's (np_place: the map's name without those suffixes), so they share it, and
each is shown the other's puppet of its player's age (NetPuppet_<Age>, host/netplay_puppet.c), as a map either age goes to
(a dungeon) showed them before. The server is unchanged: it compares the ids alone.

A one-off flag (NP_EV_FLAG: a cutscene's or a trigger's) stays its map's: it goes with its scene (the place's, which the
server checks against the sender's) and the map's variant of the place, and is set only in the same map.

This builds np_place with the C compiler and checks:
- every map a place has for an age or a state has the place's scene; every other map is its own place, its scene the id
  builds before sent for it;
- no two places share an id; the variants: _Child 1, _Adult 2, _Alternative 4 (with its age's);
- a suffix is taken off only whole and at the end, never all of a name; _MQ (another layout) stays; the place is cut to the
  room there is, and nothing is written with none;
- NpFlagEvent is still 16 bytes, the variant where the first byte of padding was;
and reads the source:
- host/netplay.c sends NP_SCENE as the place's np_scene_id (np_place of the map), never the map's own;
- host/netplay_puppet.c works the place's scene and the map's variant out when the map changes and gives both to the save;
- host/netplay_save.c sends a one-off with the variant, and sets another's only when its scene and variant are ours.

    python -I -B tests/test_netplay_place.py [--cc gcc]
"""
import argparse
import os
import re
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "gcc"]

ROOT = Path(__file__).resolve().parents[1]
HOST = ROOT / "host"

# (the supported build's maps, Banc/GameBancParam: names only, as tests/test_discord_activity.py has them)
MAPS = """BarinadeStage BigOctoStage BongoBongoStage BossRushIntervalRoom BottomOfTheWell CrumblingGanonCastle DarkLinkStage
DeadHandStage DeathMountainCrater_Adult DeathMountainCrater_Child DeathMountainTrail_Adult DeathMountainTrail_Child
Demo_ShootingLocation_Tapestry_ED DesertColossus_Adult DesertColossus_Child DinolfosStage DodongoCavern DodongoStage
EnemyMuseum FinalBattleField FireTemple FlareDancerStage ForestTemple GanonCastle GanonStage GanondorfStage
GerudoFortress_Adult GerudoThiefStage GerudoTrainingGround GerudoValley_Adult GerudoValley_Child GohmaStage GoronCity_Adult
GoronCity_Child Graveyard_Adult Graveyard_Child HountedWasteland_Adult HountedWasteland_Child HyruleCastle HyruleField_Adult
HyruleField_Child IceCavern InsideGanonCastle InsideJabuJabuBelly InsideTheDekuTree IronKnuckleBlackStage
IronKnuckleWhiteStage KakarikoVillage_Adult KakarikoVillage_Adult_Alternative KakarikoVillage_Child KokiriForest_Adult
KokiriForest_Child LizalfosStage LostWood_Adult LostWood_Child Market_Adult Market_Child MegStage MorphaStage NaboruStage
PhantomGanonStage SacredForestMeadow_Adult SacredForestMeadow_Child SageRoom ShadowTemple SpiritTemple StalfosStage
StalfosWeakStage TwinrovaStage VolvagiaStage WaterTemple WolfosStage WolfosWhiteStage ZoraDomain_Adult
ZoraDomain_Adult_Alternative ZoraDomain_Child ZoraFountain_Adult ZoraFountain_Child ZoraRiver_Adult ZoraRiver_Child""".split()

# (the places with a map for an age or a state, and their maps: one scene each)
SHARED = {
    "DeathMountainCrater": ["DeathMountainCrater_Adult", "DeathMountainCrater_Child"],
    "DeathMountainTrail": ["DeathMountainTrail_Adult", "DeathMountainTrail_Child"],
    "DesertColossus": ["DesertColossus_Adult", "DesertColossus_Child"],
    "GerudoFortress": ["GerudoFortress_Adult"],
    "GerudoValley": ["GerudoValley_Adult", "GerudoValley_Child"],
    "GoronCity": ["GoronCity_Adult", "GoronCity_Child"],
    "Graveyard": ["Graveyard_Adult", "Graveyard_Child"],
    "HountedWasteland": ["HountedWasteland_Adult", "HountedWasteland_Child"],
    "HyruleField": ["HyruleField_Adult", "HyruleField_Child"],
    "KakarikoVillage": ["KakarikoVillage_Adult", "KakarikoVillage_Adult_Alternative", "KakarikoVillage_Child"],
    "KokiriForest": ["KokiriForest_Adult", "KokiriForest_Child"],
    "LostWood": ["LostWood_Adult", "LostWood_Child"],
    "Market": ["Market_Adult", "Market_Child"],
    "SacredForestMeadow": ["SacredForestMeadow_Adult", "SacredForestMeadow_Child"],
    "ZoraDomain": ["ZoraDomain_Adult", "ZoraDomain_Adult_Alternative", "ZoraDomain_Child"],
    "ZoraFountain": ["ZoraFountain_Adult", "ZoraFountain_Child"],
    "ZoraRiver": ["ZoraRiver_Adult", "ZoraRiver_Child"],
}
VARIANTS = {"_Child": 1, "_Adult": 2, "_Adult_Alternative": 2 | 4}

HARNESS = r"""
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "netplay_proto.h"

static int failures;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); failures++; } } while (0)

/* np_place of map with room bytes: want, and the variant */
static int is(const char *map, size_t room, const char *want, unsigned variant) {
    char out[96];
    memset(out, '#', sizeof out - 1), out[sizeof out - 1] = 0;
    const unsigned v = np_place(map, out, room);
    const int ok = v == variant && !strcmp(out, want) && strlen(out) < room;
    if (!ok) fprintf(stderr, "  %s (room %u): \"%s\" %u, not \"%s\" %u\n", map, (unsigned)room, out, v, want, variant);
    return ok;
}

int main(int argc, char **argv) {
    char place[96];
    for (int i = 1; i < argc; i++) {
        const unsigned v = np_place(argv[i], place, sizeof place);
        printf("PLACE %s\t%s\t%u\t%u\t%u\n", argv[i], place, v, (unsigned)np_scene_id(place), (unsigned)np_scene_id(argv[i]));
    }
    CHECK(is("HyruleField_Child", 96, "HyruleField", NP_VARIANT_CHILD) && is("HyruleField_Adult", 96, "HyruleField", NP_VARIANT_ADULT));
    CHECK(is("ZoraDomain_Adult_Alternative", 96, "ZoraDomain", NP_VARIANT_ADULT | NP_VARIANT_ALTERNATIVE));
    CHECK(is("HyruleField_Childish", 96, "HyruleField_Childish", 0) && is("Child_Field", 96, "Child_Field", 0));   /* (whole, at the end) */
    CHECK(is("_Child", 96, "_Child", 0) && is("_Adult_Alternative", 96, "_Adult", NP_VARIANT_ALTERNATIVE));   /* (never all of it) */
    CHECK(is("WaterTemple_MQ", 96, "WaterTemple_MQ", 0) && is("", 96, "", 0));
    CHECK(is("Market_Child", 7, "Market", NP_VARIANT_CHILD) && is("Market_Child", 4, "Mar", NP_VARIANT_CHILD));   /* (cut to the room) */
    char none[4] = "###";
    CHECK(np_place("Market_Child", none, 0) == NP_VARIANT_CHILD && !strcmp(none, "###"));   /* (no room: nothing written) */
    CHECK(sizeof(NpFlagEvent) == 16 && offsetof(NpFlagEvent, key) == 4 && offsetof(NpFlagEvent, variant) == 5 &&
          offsetof(NpFlagEvent, value) == 8);
    return failures ? 1 : 0;
}
"""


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


def check_source():
    net = (HOST / "netplay.c").read_text(encoding="utf-8")
    pup = (HOST / "netplay_puppet.c").read_text(encoding="utf-8")
    sav = (HOST / "netplay_save.c").read_text(encoding="utf-8")
    proto = (HOST / "netplay_proto.h").read_text(encoding="utf-8")

    check(re.search(r"if \(known && map\[0\]\) (variant = )?np_place\(map, place, sizeof place\);", net) and
          "const uint32_t sc = place[0] ? np_scene_id(place) : 0;" in net, "netplay.c: NP_SCENE is not the place's np_scene_id")
    check("np_scene_id(map)" not in net, "netplay.c: a scene is still a map's own")

    frame = block(pup, "void hos_netplay_frame(Ctx *c) {")
    change = frame[frame.index("if (!in_map || strcmp(map, map_now)) {"):frame.index("map_since = now;")]
    check("variant_now = np_place(map_now, place, sizeof place), scene_now = in_map ? np_scene_id(place) : 0;" in change,
          "netplay_puppet.c: the place's scene and the map's variant are not worked out when the map changes")
    check("hos_netplay_save_frame(c, event, map_since, scene_now, variant_now);" in frame and "np_scene_id(map_now)" not in pup,
          "netplay_puppet.c: the save is not given the place's scene and the map's variant")
    sig = "void hos_netplay_save_frame(Ctx *c, int event, int64_t map, uint32_t scene, unsigned variant)"
    check(sig + ";" in pup and sig + " {" in sav, "hos_netplay_save_frame: the declaration and the definition differ")

    save = block(sav, sig + " {")
    check(re.search(r"e\.scene = scene, e\.variant = \(uint8_t\)variant, e\.key = ", save),
          "netplay_save.c: a one-off is sent without its map's variant")
    check("k < 0 || in.scene != scene || in.variant != variant ||" in save,
          "netplay_save.c: another's one-off is set in another map of the place")

    check(re.search(r"uint8_t key;[^\n]*\n\s*uint8_t variant;[^\n]*\n\s*uint8_t pad\[2\];\n\s*uint64_t value;", proto) and
          'sizeof(NpFlagEvent) == 16' in proto, "netplay_proto.h: NpFlagEvent's variant is not where its first padding byte was")
    check(re.search(r"\{\"_Alternative\", NP_VARIANT_ALTERNATIVE\}, \{\"_Child\", NP_VARIANT_CHILD\}, \{\"_Adult\", NP_VARIANT_ADULT\}",
                    proto), "netplay_proto.h: np_place does not take off _Alternative before the age")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default=os.environ.get("CC", "gcc"))
    a = p.parse_args()
    check_source()
    with tempfile.TemporaryDirectory(prefix="netplay-place-") as tmp:
        root = Path(tmp).resolve()
        src, exe = root / "place_test.c", root / "place_test"
        src.write_text(HARNESS, encoding="utf-8")
        windows = os.name == "nt"
        extra = {"creationflags": subprocess.CREATE_NO_WINDOW | subprocess.BELOW_NORMAL_PRIORITY_CLASS} if windows else {}
        build = subprocess.run([a.cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(HOST), str(src), "-o", str(exe)], **extra)
        check(build.returncode == 0, "netplay_proto.h did not compile: see the compiler's output above")
        run = subprocess.run([str(exe), *MAPS], capture_output=True, text=True, encoding="utf-8", **extra)
        print(run.stderr, end="")
        check(run.returncode == 0, "np_place's checks failed")
    rows = {}
    for line in run.stdout.splitlines():
        if line.startswith("PLACE "):
            name, place, variant, scene, own = line[6:].split("\t")
            rows[name] = (place, int(variant), int(scene), int(own))
    check(sorted(rows) == sorted(MAPS), "not every map was given a place")

    places = {}
    for name, (place, variant, scene, own) in rows.items():
        places.setdefault(place, []).append(name)
    ids = {}
    for place, names in places.items():
        scenes = {rows[n][2] for n in names}
        check(len(scenes) == 1, f"{place}'s maps have more than one scene")
        ids.setdefault(scenes.pop(), []).append(place)
    check(all(len(v) == 1 for v in ids.values()), "two places share a scene id: " + str([v for v in ids.values() if len(v) > 1]))
    for place, names in SHARED.items():
        check(sorted(places.get(place, [])) == sorted(names), f"{place}'s scene is not its maps' {names}: {places.get(place)}")
        for n in names:
            check(rows[n][1] == VARIANTS[n[len(place):]], f"{n}'s variant is {rows[n][1]}, not {VARIANTS[n[len(place):]]}")
    shared = {n for names in SHARED.values() for n in names}
    for name in MAPS:
        if name not in shared:
            place, variant, scene, own = rows[name]
            check(place == name and variant == 0 and scene == own,
                  f"{name}, a map either age goes to, is not its own place with the scene builds before sent")
    print(f"PASS: {len(MAPS)} maps in {len(places)} places; the maps of the {len(SHARED)} places with a map for an age or a "
          "state share its scene; a one-off stays its own map's")


if __name__ == "__main__":
    main()
