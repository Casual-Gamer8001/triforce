"""The Graphics page's Foliage and Rain rows (nx2/scene_assets.py, host/scenes.c, host/scene_rules.h, gpu/vk/vk_menu.cpp).

Setup's build makes lighter copies of the game's own settings files (each place's foliage, the rainy weathers) from the
player's files, and the host serves a copy in place of the game's file when a row asks for it. Checked here, on files,
packs and a romfs made up by the test (no game file is read):

- The BYML changes: each made in place, the file's size and every other byte as they were; a bool for a bool, a float
  scaled, an int or a uint for its own type; a key the file lacks is not added and one of another type is left alone;
  little- and big-endian files; a file that is no BYML comes back as it was.
- The weathers: those that say they rain (IsRain), and those with the effect of one that does (the escape's GanonRainy),
  made dry (IsRain off, RainExposureRate 0, the clear weather's WeatherEffect); the damp places', the snow, the clouds and
  the clear weather itself as they were.
- The build end to end on a made-up romfs (the dictionaries' pack, loose places, the foliage pack, the weathers' pack, effect
  actors' packs): each variant's folder has only the files that changed, in lower case, the packs as zstd frames without the
  dictionary whose SARC is the game's with only those settings changed, every other file in them byte for byte the same;
  Foliage Off's withered Deku Tree's leaf drop with its ELink user named away (6 bytes); the village's leaves (played without\n  their pack), a leaf effect that marks something, and other effects not written.
- The host's rules (host/scene_rules.h, compiled and run): which folder serves which file for each row's value, and the
  rows read from the options file with the environment over them, held to their range; mods.c asks the rows after the
  button prompts, only where no mod has the file; the folders' names are the tool's; the menu's rows are kept under the
  keys the host reads, Full and On by default, and its hints look for files the tool writes.

    python -I -B tests/test_scene_assets.py [--cc gcc]
"""
import argparse
import os
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "gcc"]
RUN_ALL_MODULES = ["zstandard"]

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "nx2"))
import scene_assets as S  # noqa: E402


def check(cond, what):
    if not cond:
        raise SystemExit("FAIL: " + what)


# ---- made-up files ----

def byml(root, e="<"):
    """A BYML (version 7) of a dictionary of bools, ints (int), uints (("u", n)), floats, strings and dictionaries"""
    keys, strings = set(), set()

    def walk(d):
        for k, v in d.items():
            keys.add(k)
            if isinstance(v, dict):
                walk(v)
            elif isinstance(v, str):
                strings.add(v)
    walk(root)
    keys, strings = sorted(keys), sorted(strings)

    def table(names):
        offs, body = [], b""
        start = 4 + 4 * (len(names) + 1)
        for n in names:
            offs.append(start + len(body))
            body += n.encode() + b"\0"
        offs.append(start + len(body))
        t = bytes([0xC2]) + len(names).to_bytes(3, "little" if e == "<" else "big") + struct.pack(e + "%dI" % len(offs), *offs) + body
        return t + b"\0" * (-len(t) % 4)

    head = 16
    key_table = table(keys)
    str_table = table(strings) if strings else b""
    nodes = bytearray()
    base = head + len(key_table) + len(str_table)

    def put(d):
        at = base + len(nodes)
        items = sorted(d.items(), key=lambda kv: keys.index(kv[0]))
        nodes.extend(b"\0" * (4 + 8 * len(items)))
        nodes[at - base] = S.T_DICT
        nodes[at - base + 1:at - base + 4] = len(items).to_bytes(3, "little" if e == "<" else "big")
        for i, (k, v) in enumerate(items):
            if isinstance(v, dict):
                t, val = S.T_DICT, put(v)
            elif isinstance(v, bool):
                t, val = S.T_BOOL, struct.pack(e + "I", int(v))
            elif isinstance(v, tuple):
                t, val = S.T_UINT, struct.pack(e + "I", v[1])
            elif isinstance(v, int):
                t, val = S.T_INT, struct.pack(e + "i", v)
            elif isinstance(v, float):
                t, val = S.T_FLOAT, struct.pack(e + "f", v)
            else:
                t, val = S.T_STRING, struct.pack(e + "I", strings.index(v))
            if t == S.T_DICT:
                val = struct.pack(e + "I", val)
            entry = at - base + 4 + 8 * i
            nodes[entry:entry + 3] = keys.index(k).to_bytes(3, "little" if e == "<" else "big")
            nodes[entry + 3] = t
            nodes[entry + 4:entry + 8] = val
        return at

    put(root)
    magic = b"YB" if e == "<" else b"BY"
    return magic + struct.pack(e + "HIII", 7, head, head + len(key_table) if strings else 0, base) + key_table + str_table + bytes(nodes)


def sarc(files):
    """A SARC (little-endian) of {name: bytes}, in name-hash order, each file 8-aligned"""
    def h(name):
        v = 0
        for c in name.encode():
            v = (v * 0x65 + c) & 0xFFFFFFFF
        return v
    names = sorted(files, key=h)
    sfnt, offs = b"", []
    for n in names:
        offs.append(len(sfnt))
        sfnt += n.encode() + b"\0"
        sfnt += b"\0" * (-len(sfnt) % 4)
    data, places = b"", []
    for n in names:
        data += b"\0" * (-len(data) % 8)
        places.append((len(data), len(data) + len(files[n])))
        data += files[n]
    sfat = b"SFAT" + struct.pack("<HHI", 12, len(names), 0x65)
    for n, o, (s, e) in zip(names, offs, places):
        sfat += struct.pack("<IIII", h(n), 0x01000000 | (o // 4), s, e)
    body = sfat + b"SFNT" + struct.pack("<HH", 8, 0) + sfnt
    data_at = 0x14 + len(body)
    data_at += -data_at % 8
    out = b"SARC" + struct.pack("<HHIIHH", 0x14, 0xFEFF, data_at + len(data), data_at, 0x100, 0) + body
    return out + b"\0" * (data_at - len(out)) + data


def value(b, key):
    return S.byml_value(b, S.byml_root(b), key)


# ---- the checks ----

def check_byml():
    for e in ("<", ">"):
        game = byml({"IsEnableTurf": True, "IsEnableMoss": True, "IsEnableForest": True, "TurfDensity": 200.0, "TurfMinBlades": 16,
                     "Name": "Kokiri", "LodSetting_hh": {"Dist_LowTree": 50.0}, "IsEnableStone": 1}, e)
        off, keys = S.edit_byml(game, S.FOLIAGE["foliage-off"])
        check(len(off) == len(game), e + ": the size changed")
        check(sorted(keys) == ["IsEnableMoss", "IsEnableTurf"], e + ": Off changed %s" % keys)
        check(value(off, "IsEnableTurf") is False and value(off, "IsEnableMoss") is False, e + ": the layers are still on")
        check(value(off, "IsEnableForest") is True, e + ": the trees were left out")
        check(value(off, "IsEnableStone") == 1, e + ": an int was taken for a bool")
        check(S.byml_root(off)[1].keys() == S.byml_root(game)[1].keys(), e + ": a key was added")
        diff = [i for i in range(len(game)) if game[i] != off[i]]
        check(len(diff) == 2, e + ": %d bytes changed, not the two values' own" % len(diff))
        red, keys = S.edit_byml(game, S.FOLIAGE["foliage-reduced"])
        # (TurfDensity divides the game's density terms, higher is sparser: half the grass is twice the value)
        check(sorted(keys) == ["IsEnableMoss", "TurfDensity"] and value(red, "TurfDensity") == 400.0 and value(red, "IsEnableTurf") is True,
              e + ": Reduced: %s" % keys)
        same, keys = S.edit_byml(game, {"IsEnableUndergrowth8": False, "Name": 3, "TurfMinBlades": 16})
        check(same is game and not keys, e + ": nothing to change, yet %s" % keys)
        u = byml({"WeatherEffect": ("u", 2866033390)}, e)
        new, keys = S.edit_byml(u, {"WeatherEffect": 2117934662})
        check(keys == ["WeatherEffect"] and value(new, "WeatherEffect") == 2117934662, e + ": a uint")
    junk = b"SARC" + bytes(40)
    check(S.edit_byml(junk, S.FOLIAGE["foliage-off"]) == (junk, []), "a file that is no BYML was changed")
    check(S.edit_byml(b"YB", {"x": True}) == (b"YB", []), "a cut-short file was changed")


def weathers():
    w = S.WEATHER
    return {
        S.DEFAULT_WEATHER: byml({"Name": "clear", "WeatherEffect": ("u", 2117934662)}),
        w + "Rainy.x.bgyml": byml({"IsRain": True, "RainExposureRate": 0.75, "WeatherEffect": ("u", 254390432), "FogDensity": 1.0}),
        w + "Thunderstorm.x.bgyml": byml({"IsRain": True, "RainExposureRate": 0.9, "WeatherEffect": ("u", 2866033390)}),
        w + "GanonRainy.x.bgyml": byml({"RainExposureRate": 0.75, "WeatherEffect": ("u", 2866033390)}),
        w + "Kokiri.x.bgyml": byml({"IsRain": False, "RainExposureRate": 0.4, "WeatherEffect": ("u", 2117934662)}),
        w + "Snowy.x.bgyml": byml({"IsRain": False, "WeatherEffect": ("u", 1207314365)}),
        w + "Cloudy.x.bgyml": byml({"FogDensity": 1.0, "Name": "cloudy"}),
    }


def check_weathers():
    files = weathers()
    dried = S.dry_weathers(files)
    names = sorted(n[len(S.WEATHER):].split(".")[0] for n in dried)
    check(names == ["GanonRainy", "Rainy", "Thunderstorm"], "the dry weathers: %s" % names)
    for n, (new, keys) in dried.items():
        check(len(new) == len(files[n]), n + ": the size changed")
        check(value(new, "IsRain") in (None, False) and value(new, "RainExposureRate") == 0.0 and value(new, "WeatherEffect") == 2117934662,
              n + ": not dry")
    check(value(dried[S.WEATHER + "Rainy.x.bgyml"][0], "FogDensity") == 1.0, "a rainy day lost its fog")
    check(S.dry_weathers({k: v for k, v in files.items() if k != S.DEFAULT_WEATHER and "Rainy" not in k and "Thunder" not in k}) == {},
          "a weather that does not rain was changed")


def romfs(tmp):
    import zstandard
    root = Path(tmp) / "romfs"
    dictionary = zstandard.train_dictionary(4096, [byml({"IsEnableTurf": True, "TurfDensity": float(i), "Name": "place %d" % i})
                                                   for i in range(200)])
    dic = dictionary.as_bytes()
    (root / "Pack").mkdir(parents=True)
    (root / "Pack" / "ZsDic.pack.zs").write_bytes(zstandard.ZstdCompressor().compress(sarc({"zs.zsdic": b"zs " * 300, "pack.zsdic": dic})))
    packer = zstandard.ZstdCompressor(dict_data=zstandard.ZstdCompressionDict(dic))
    places = {
        "KokiriForest_Child": {"IsEnableTurf": True, "IsEnableMoss": True, "IsEnableUndergrowth8": True, "TurfDensity": 150.0},
        "WaterTemple": {"IsEnableStone": True},
        "GoronCity_Child": {"IsEnableForest": True},
    }
    loose = root / "Foliage" / "ResFoliageScene"
    loose.mkdir(parents=True)
    pack = {}
    for name, d in places.items():
        b = byml(d)
        (loose / ("%s.game__foliage__ResFoliageScene.bgyml" % name)).write_bytes(b)
        pack["Foliage/ResFoliageScene/%s.game__foliage__ResFoliageScene.bgyml" % name] = b
    pack["Foliage/ResFoliageScene/FireTemple_MQ.game__foliage__ResFoliageScene.bgyml"] = byml({"IsEnableStone": True, "IsEnableMoss": True})
    pack["Foliage/ResFlower/Flower.game__foliage__ResFlower.bgyml"] = byml({"IsEnableTurf": True})   # (not a place's settings)
    (root / "Pack" / "Foliage.pack.zs").write_bytes(packer.compress(sarc(pack)))
    env = dict(weathers())
    env["WorldMgr/ResEnvPalette/Day.x.bgyml"] = byml({"IsRain": True})   # (not a weather)
    (root / "Pack" / "EnvPalette.pack.zs").write_bytes(packer.compress(sarc(env)))
    # (effect actors: the withered Deku Tree's leaf drop, the village's drifting leaves (played without their pack: not made),
    # the Lost Woods' hidden hole's leaves (a mark, kept), and a fog (no leaves))
    actors = {}
    (root / "Pack" / "Actor").mkdir(parents=True)
    for name in ("EftLoc_DekunoKiSama_LeafDrop_00", "EftLoc_KokiriForest_Leaf_00", "EftLoc_HideHole_ID302_Leaf_00", "EftLoc_DekunoKiSama_BackFog_00"):
        actors[name] = {
            "Actor/%s.engine__actor__ActorParam.bgyml" % name: byml({"Components": {"ELinkRef": "?Component/ELink/%s.engine__component__ELinkParam.bgyml" % name}}),
            "Component/ELink/%s.engine__component__ELinkParam.bgyml" % name: byml({"UserName": name}),
        }
        (root / "Pack" / "Actor" / ("%s.pack.zs" % name)).write_bytes(packer.compress(sarc(actors[name])))
    return root, pack, env, actors


def check_end_to_end():
    import zstandard
    with tempfile.TemporaryDirectory(prefix="scenes-") as tmp:
        root, pack, env, actors = romfs(tmp)
        out = Path(tmp) / "scenes"
        written = S.make(str(root), str(out), log=lambda line: None)
        check(sorted(written["foliage-reduced"]) == sorted([S.FOLIAGE_DIR + "/KokiriForest_Child.game__foliage__ResFoliageScene.bgyml",
                                                            S.FOLIAGE_PACK]), "Reduced wrote %s" % written["foliage-reduced"])
        leaf = S.ACTOR_DIR + "/EftLoc_DekunoKiSama_LeafDrop_00.pack.zs"
        check(len(written["foliage-off"]) == 4 and S.FOLIAGE_PACK in written["foliage-off"] and leaf in written["foliage-off"],
              "Off wrote %s" % written["foliage-off"])
        check(written[S.RAIN_OFF] == [S.ENV_PACK], "Rain Off wrote %s" % written[S.RAIN_OFF])
        on_disk = sorted(str(p.relative_to(out)).replace(os.sep, "/") for p in out.rglob("*") if p.is_file())
        check(all(p == p.lower() for p in on_disk), "a name is not in lower case: %s" % on_disk)
        check("foliage-off/foliage/resfoliagescene/goroncity_child.game__foliage__resfoliagescene.bgyml" not in on_disk,
              "a place with nothing to leave out was written")
        kokiri = (out / "foliage-off/foliage/resfoliagescene/kokiriforest_child.game__foliage__resfoliagescene.bgyml").read_bytes()
        check(value(kokiri, "IsEnableTurf") is False and value(kokiri, "IsEnableUndergrowth8") is False, "Kokiri's grass is still on")
        for variant, rel, game in (("foliage-off", "pack/foliage.pack.zs", pack), ("foliage-reduced", "pack/foliage.pack.zs", pack),
                                   ("rain-off", "pack/envpalette.pack.zs", env)):
            frame = (out / variant / rel).read_bytes()
            check(zstandard.get_frame_parameters(frame).dict_id == 0, rel + ": the frame names a dictionary")
            mine = zstandard.ZstdDecompressor().decompressobj().decompress(frame)
            theirs = sarc(game)
            check(len(mine) == len(theirs), variant + ": the pack's size changed")
            places = S.sarc_files(mine)
            check(places == S.sarc_files(theirs), variant + ": the pack's files moved")
            changed = sorted(n for n, (s, e) in places.items() if mine[s:e] != theirs[s:e])
            outside = mine[:min(s for s, e in places.values())] == theirs[:min(s for s, e in places.values())]
            check(outside, variant + ": the pack's tables changed")
            if variant == "rain-off":
                check([n.split("/")[-1].split(".")[0] for n in changed] == ["GanonRainy", "Rainy", "Thunderstorm"], "rain-off changed %s" % changed)
            elif variant == "foliage-off":
                check(len(changed) == 3 and not any("ResFlower" in n or "GoronCity" in n for n in changed), "foliage-off changed %s" % changed)
            else:
                check([n.split("/")[-1].split(".")[0] for n in changed] == ["KokiriForest_Child", "FireTemple_MQ"][::-1] or
                      sorted(n.split("/")[-1].split(".")[0] for n in changed) == ["FireTemple_MQ", "KokiriForest_Child"],
                      "foliage-reduced changed %s" % changed)
        # (Foliage Off's falling leaves: the leaf actor's pack with its ELink user named away, 6 bytes of it, the rest as it was;
        # the hidden hole's leaves and the fog not written)
        frame = (out / "foliage-off" / leaf.lower()).read_bytes()
        check(zstandard.get_frame_parameters(frame).dict_id == 0, leaf + ": the frame names a dictionary")
        mine = zstandard.ZstdDecompressor().decompressobj().decompress(frame)
        theirs = sarc(actors["EftLoc_DekunoKiSama_LeafDrop_00"])
        check(len(mine) == len(theirs) and S.sarc_files(mine) == S.sarc_files(theirs), leaf + ": the pack's size or files changed")
        check(sum(1 for i in range(len(mine)) if mine[i] != theirs[i]) == 6, leaf + ": more than the user's name changed")
        places = S.sarc_files(mine)
        link = next(n for n in places if n.startswith(S.ELINK_DIR))
        user = mine[slice(*places[link])]
        check(re.search(rb"NoLeaf_DekunoKiSama_LeafDrop_00\0", user) and b"EftLoc_" not in user, leaf + ": the ELink user is still the game's")
        check(not any("hidehole" in p or "backfog" in p or "kokiriforest_leaf" in p for p in on_disk),
              "a leaf effect that marks something, one played without its pack, or no leaf, was written")
        check(S.no_effect(byml({"UserName": "Npc_Saria"})) == (byml({"UserName": "Npc_Saria"}), []), "another user was renamed")
        check(S.no_effect(b"SARC" + bytes(40))[1] == [], "a file that is no BYML was changed")
        # (game files without these packs: nothing to write, no error)
        bare = Path(tmp) / "bare"
        (bare / "Pack").mkdir(parents=True)
        (bare / "Pack" / "ZsDic.pack.zs").write_bytes((root / "Pack" / "ZsDic.pack.zs").read_bytes())
        check(not any(S.make(str(bare), str(Path(tmp) / "none"), log=lambda line: None).values()), "files written from nothing")


HARNESS = r'''
#include <stdio.h>
#include <stdlib.h>
#include "scene_rules.h"
int main(int argc, char **argv) {
    if (argc == 5 && argv[1][0] == 'f') {   /* f <key> <foliage> <rain>: the folder, or - */
        const char *f = scene_folder(argv[2], atoi(argv[3]), atoi(argv[4]));
        printf("%s\n", f ? f : "-");
        return 0;
    }
    if (argc == 5 && argv[1][0] == 'r') {   /* r <env, or -> <file value> <hi>: the row */
        printf("%d\n", scene_row(argv[2][0] == '-' && !argv[2][1] ? NULL : argv[2], atoi(argv[3]), atoi(argv[4])));
        return 0;
    }
    return 2;
}
'''


def check_host(cc):
    with tempfile.TemporaryDirectory(prefix="scenes-host-") as tmp:
        c, exe = Path(tmp) / "rules.c", Path(tmp) / "rules"
        c.write_text(HARNESS, encoding="utf-8")
        subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "host"), str(c), "-o", str(exe)], check=True)

        def run(*a):
            return subprocess.run([str(exe)] + [str(x) for x in a], check=True, capture_output=True, text=True).stdout.strip()

        place = "foliage/resfoliagescene/kokiriforest_child.game__foliage__resfoliagescene.bgyml"
        check(run("f", place, 0, 0) == "-", "Full served a lighter place")
        check(run("f", place, 1, 0) == "foliage-reduced" and run("f", place, 2, 1) == "foliage-off", "a place's foliage not by the row")
        check(run("f", "pack/foliage.pack.zs", 2, 0) == "foliage-off" and run("f", "pack/foliage.pack.zs", 0, 1) == "-", "the foliage pack")
        check(run("f", "pack/envpalette.pack.zs", 2, 0) == "-" and run("f", "pack/envpalette.pack.zs", 0, 1) == "rain-off", "the weathers' pack")
        actor = "pack/actor/eftloc_dekunokisama_leafdrop_00.pack.zs"
        check(run("f", actor, 2, 0) == "foliage-off" and run("f", actor, 1, 1) == "-" and run("f", actor, 0, 1) == "-",
              "the falling leaves' actors not by Foliage Off alone")
        for other in ("pack/actor/npc_saria.pack.zs", "pack/actor/eftloc_x/y.pack.zs", "pack/actor/eftloc_.pack.zs",
                      "pack/actor/eftloc_a.pack.zs.bak", "pack/actor/eftloc_a.bgyml"):
            check(run("f", other, 2, 0) == "-", other + " was served")
        for other in ("foliage/resfoliagescene/x/y.bgyml", "foliage/resfoliagescene/.bgyml", "foliage/resflower/a.bgyml",
                      "pack/bootup.nin_ounce_nvn2.pack.zs", "foliage/resfoliagescene/a.bgyml.zs", "pack/foliage.pack"):
            check(run("f", other, 2, 1) == "-", other + " was served")
        check(run("f", place, 3, 0) == "-" and run("f", "pack/envpalette.pack.zs", 0, 2) == "-", "a value past the row was served")
        check(run("r", "-", 2, 2) == "2" and run("r", "1", 2, 2) == "1" and run("r", "0", 2, 2) == "0", "the environment over the file")
        check(run("r", "off", 2, 2) == "2" and run("r", "", 1, 2) == "1" and run("r", "1x", 1, 2) == "1", "a word in the environment")
        check(run("r", "-", 7, 2) == "0" and run("r", "5", 1, 2) == "0" and run("r", "-", -1, 1) == "0", "a value past the row")
        check(run("r", "99999999999", 1, 2) == "1", "a number too long for the row")
    # (the host's other parts: where the rows are asked, what they read, the folders' names)
    mods = (ROOT / "host" / "mods.c").read_text(encoding="utf-8")
    check("return hos_prompts_romfs(key, out, cap) || hos_scenes_romfs(key, out, cap);" in mods,
          "host/mods.c does not ask the rows after the prompts, where no mod has the file")
    scenes = (ROOT / "host" / "scenes.c").read_text(encoding="utf-8")
    for want in ('hos_ini_option("foliage", 0)', 'hos_ini_option("rain", 0)', 'getenv("HOS_FOLIAGE")', 'getenv("HOS_RAIN")',
                 "int hos_scenes_romfs(const char *key, char *out, size_t cap)"):
        check(want in scenes, "host/scenes.c lacks " + want)
    rules = (ROOT / "host" / "scene_rules.h").read_text(encoding="utf-8")
    folders = set(re.findall(r'"(foliage-[a-z]+|rain-[a-z]+)"', rules + scenes))
    check(folders == set(S.FOLIAGE) | {S.RAIN_OFF}, "the host's folders %s are not the tool's" % sorted(folders))
    # (the menu: the rows' keys are the host's, their defaults the game as it is, the hints' files the tool's)
    menu = (ROOT / "gpu" / "vk" / "vk_menu.cpp").read_text(encoding="utf-8")
    header = (ROOT / "gpu" / "vk" / "vk_menu.h").read_text(encoding="utf-8")
    check(re.search(r'\{TAB_GRAPHICS, "Foliage", &opts\.foliage, 0, 2, 1, tx_foliage,', menu) is not None, "the menu's Foliage row")
    check(re.search(r'\{TAB_GRAPHICS, "Rain", &opts\.rain, 0, 1, 1, tx_rain,', menu) is not None, "the menu's Rain row")
    check(re.search(r"^\s*int foliage = 0;", header, re.M) and re.search(r"^\s*int rain = 0;", header, re.M), "the rows' defaults")
    for rel in re.findall(r'"((?:foliage-[a-z]+|rain-off)/pack/[a-z.]+)"', menu):
        variant, name = rel.split("/", 1)
        check(name in (S.FOLIAGE_PACK.lower(), S.ENV_PACK.lower()) and variant in set(S.FOLIAGE) | {S.RAIN_OFF},
              "the menu's hint looks for %s, which the tool does not write" % rel)
    make = (ROOT / "nx2" / "make_game.py").read_text(encoding="utf-8")
    check("make_scenes(romfs, out)" in make and '"scene_assets.py")' in make, "nx2/make_game.py does not make the files, or keys the lift on them")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default="gcc")
    a = p.parse_args()
    check_byml()
    check_weathers()
    check_end_to_end()
    check_host(a.cc)
    print("ok: the settings changed in place, the rainy weathers made dry, the build's folders, and the host's rules")


if __name__ == "__main__":
    main()
