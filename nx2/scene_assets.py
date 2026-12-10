"""(Triforce, 11-24) Lighter scenes for lower-end PCs: the Graphics page's Foliage and Rain rows (gpu/vk/vk_menu.cpp, served
by host/scenes.c). The game keeps what each place grows and what each weather does in small settings files of its own, so
the rows change those settings, as the game would read them from a place made lighter; the renderer draws what it is given.

What it writes under --out (Setup's build: <game>/scenes, by nx2/make_game.py Scenes), each name in lower case as
host/scenes.c asks for it (mods.c's keys), and only the files that come out different from the game's:
- foliage-reduced/ and foliage-off/: the places' foliage settings, Foliage/ResFoliageScene/<place>...bgyml (a BYML each,
  loose in the romfs) and Pack/Foliage.pack.zs (a SARC that holds the same settings and more places' own), with FOLIAGE's
  changes: Reduced thins the grass to half (TurfDensity twice the game's: the game's programs divide by it, so higher is
  sparser, as v0.8.1's Simulated turf page says, gpu/vk/sim_turf_settings.h) and leaves out the second undergrowth layer, the moss and the
  frost; Off leaves out the grass, both undergrowth layers (bushes, ferns), the moss, the frost and the small stones. The
  trees (IsEnableForest) and whatever a place sets nothing for stay as the game has them.
  Foliage Off also leaves out the withered Deku Tree's falling leaves (FALLING_LEAVES): the leaf-drop effect actors
  Kokiri Forest's map shows once the Deku Tree has died (EftLoc_DekunoKiSama_LeafDrop_00 over its meadow and
  _Tunnel_LeafDrop_00 in the way to it). Each plays its effect through the ELink user its pack's ELinkParam names
  (Pack/Actor/<actor>.pack.zs); that name is made one no user has ("NoLeaf_" for "EftLoc_"), so the actor is placed and
  lives as before and plays nothing (seen in the game, 11-26: no crash, 28 fewer draws a frame in the meadow). The
  village's own drifting leaves (EftLoc_KokiriForest_Leaf_00) are ConstPassive placements the game plays without opening
  their pack: an edit of it changes nothing, so it is not made. A leaf effect that marks something is no ambience and
  stays (EftLoc_HideHole_*: the leaves over the Lost Woods' hidden hole).
- rain-off/: Pack/EnvPalette.pack.zs with each weather that rains made dry. A weather rains when it says so (IsRain), or
  when its WeatherEffect is the effect of one that says so (GanonRainy, the storm of the escape from Ganon's castle, has the
  thunderstorm's effect and no IsRain). Dry: IsRain off, RainExposureRate (the wet surfaces) 0, and the WeatherEffect (the
  falling rain, the lightning) that of the clear weather, Default. The light, the colours and the fog stay: a rainy day
  still looks like one. The damp places' wet look (Kokiri, Zora's Domain: no rain) and the snow stay too.
Every change is made in place, a value for a value of the same size, so each file keeps its size byte for byte and the
game's resource size table (the memory the game makes for a file) holds it as it holds the game's own. A key a file does not
have stays the game's default: nothing is added. The packs are written as zstd frames without the dictionary, which the
game's decoder takes (nx2/prompt_assets.py title_messages).

    python nx2/scene_assets.py --romfs <romfs> --out <folder>
"""
import argparse
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))

ZSDIC = "Pack/ZsDic.pack.zs"
FOLIAGE_DIR = "Foliage/ResFoliageScene"
FOLIAGE_PACK = "Pack/Foliage.pack.zs"
ENV_PACK = "Pack/EnvPalette.pack.zs"
WEATHER = "WorldMgr/ResWeatherInfluenceParam/"
DEFAULT_WEATHER = WEATHER + "Default.game__wm__ResWeatherInfluenceParam.bgyml"

# The rows' variants (host/scenes.c kVariants: its folders), each key's new value: a bool, or ("times", f) for a float
FOLIAGE = {
    "foliage-reduced": {"TurfDensity": ("times", 2.0), "IsEnableUndergrowth8": False, "IsEnableMoss": False,
                        "IsEnableFrost": False},
    "foliage-off": {"IsEnableTurf": False, "IsEnableUndergrowth4": False, "IsEnableUndergrowth8": False,
                    "IsEnableMoss": False, "IsEnableFrost": False, "IsEnableStone": False},
}
RAIN_OFF = "rain-off"
# (Foliage Off) the falling leaves' effect actors, by their packs' names; what marks something is kept (HideHole)
ACTOR_DIR = "Pack/Actor"
FALLING_LEAVES = re.compile(r"^EftLoc_(?!HideHole)\w*_LeafDrop_\d+$")
ELINK_DIR = "Component/ELink/"
NO_EFFECT = (b"EftLoc_", b"NoLeaf_")   # (an ELink user's name, made one no user has: the same length)

T_STRING, T_DICT, T_BOOL, T_INT, T_FLOAT, T_UINT = 0xA0, 0xC1, 0xD0, 0xD1, 0xD2, 0xD3


# ---- BYML: the root dictionary's scalar values, changed in place ----

def byml_root(b):
    """(endian, {key: (type, offset of its 4-byte value)}) of a BYML's root dictionary; None for anything else (another
    magic, no root, a root that is no dictionary, offsets out of the file)"""
    if len(b) < 16 or b[:2] not in (b"YB", b"BY"):
        return None
    e = "<" if b[:2] == b"YB" else ">"
    keys_at, _, root_at = struct.unpack_from(e + "III", b, 4)

    def u24(at):
        return int.from_bytes(b[at:at + 3], "little" if e == "<" else "big")

    if not keys_at or not root_at or keys_at + 4 > len(b) or root_at + 4 > len(b) or b[keys_at] != 0xC2 or b[root_at] != T_DICT:
        return None
    nkeys = u24(keys_at + 1)
    if keys_at + 8 + 4 * nkeys > len(b):
        return None
    offs = struct.unpack_from(e + "%dI" % (nkeys + 1), b, keys_at + 4)
    names = []
    for i in range(nkeys):
        at = keys_at + offs[i]
        end = b.find(b"\0", at)
        if at >= len(b) or end < 0:
            return None
        names.append(b[at:end].decode("utf-8", "replace"))
    n = u24(root_at + 1)
    if root_at + 4 + 8 * n > len(b):
        return None
    out = {}
    for i in range(n):
        at = root_at + 4 + 8 * i
        k = u24(at)
        if k < len(names):
            out[names[k]] = (b[at + 3], at + 4)
    return e, out


def byml_value(b, root, key):
    """The root's value for key (bool, int, float; a string's index is no value here), or None"""
    e, entries = root
    if key not in entries:
        return None
    t, at = entries[key]
    raw = b[at:at + 4]
    if t == T_BOOL:
        return struct.unpack(e + "I", raw)[0] != 0
    if t == T_INT:
        return struct.unpack(e + "i", raw)[0]
    if t == T_UINT:
        return struct.unpack(e + "I", raw)[0]
    if t == T_FLOAT:
        return struct.unpack(e + "f", raw)[0]
    return None


def edit_byml(b, edits):
    """b with edits ({key: new value}) made in place: a bool for a bool, ("times", f) for a float, an int for an int or a
    uint, a float for a float. A key the file does not have, or has as another type, is left alone. (the new bytes, the keys
    changed); the bytes are b's object when nothing changed"""
    root = byml_root(b)
    if root is None:
        return b, []
    e, entries = root
    out = bytearray(b)
    changed = []
    for key, want in edits.items():
        if key not in entries:
            continue
        t, at = entries[key]
        old = bytes(out[at:at + 4])
        if isinstance(want, bool):
            if t != T_BOOL:
                continue
            new = struct.pack(e + "I", 1 if want else 0)
        elif isinstance(want, tuple) and want[0] == "times":
            if t != T_FLOAT:
                continue
            new = struct.pack(e + "f", struct.unpack(e + "f", old)[0] * want[1])
        elif isinstance(want, float):
            if t != T_FLOAT:
                continue
            new = struct.pack(e + "f", want)
        elif isinstance(want, int):
            if t not in (T_INT, T_UINT):
                continue
            new = struct.pack(e + ("i" if t == T_INT else "I"), want)
        else:
            raise ValueError("%s: no rule for %r" % (key, want))
        if new != old:
            out[at:at + 4] = new
            changed.append(key)
    return (bytes(out), changed) if changed else (b, [])


# ---- SARC: its files' places, for changes in place ----

def sarc_files(b):
    """{name: (start, end)} of a SARC's files, absolute in b (little-endian, as the game's are)"""
    if b[:4] != b"SARC":
        raise ValueError("not a SARC")
    hl, = struct.unpack_from("<H", b, 4)
    data, = struct.unpack_from("<I", b, 12)
    if b[hl:hl + 4] != b"SFAT":
        raise ValueError("no SFAT")
    n, = struct.unpack_from("<H", b, hl + 6)
    names = hl + 12 + 16 * n + 8
    out = {}
    for i in range(n):
        attr, start, end = struct.unpack_from("<III", b, hl + 12 + 16 * i + 4)
        o = names + (attr & 0xFFFFFF) * 4
        out[b[o:b.index(b"\0", o)].decode("utf-8")] = (data + start, data + end)
    return out


# ---- the game's files ----

def pack_dictionary(romfs):
    """the packs' zstd dictionary, pack.zsdic, out of Pack/ZsDic.pack.zs (a SARC, itself zstd without a dictionary)"""
    import zstandard
    with open(os.path.join(romfs, *ZSDIC.split("/")), "rb") as f:
        b = zstandard.ZstdDecompressor().decompressobj().decompress(f.read())
    for name, (s, e) in sarc_files(b).items():
        if name == "pack.zsdic":
            return b[s:e]
    raise ValueError("no pack.zsdic in " + ZSDIC)


def read_pack(romfs, rel, dictionary):
    import zstandard
    with open(os.path.join(romfs, *rel.split("/")), "rb") as f:
        raw = f.read()
    d = zstandard.ZstdDecompressor(dict_data=zstandard.ZstdCompressionDict(dictionary)).decompressobj()
    parts = []
    for at in range(0, len(raw), 1 << 16):
        parts.append(d.decompress(raw[at:at + (1 << 16)]))
        if d.eof:
            break
    return b"".join(parts)


def write_file(out, variant, rel, data, packed):
    """<out>/<variant>/<rel in lower case>, a zstd frame without the dictionary where packed"""
    path = os.path.join(out, variant, *rel.lower().split("/"))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    if packed:
        import zstandard
        data = zstandard.ZstdCompressor(level=3).compress(data)
    with open(path, "wb") as f:
        f.write(data)


def edit_pack(b, names, edits):
    """The SARC b with each of its files in names given edits(name, bytes) -> (bytes of the same size, keys changed), in
    place; (the new SARC, {name: keys changed}), the SARC b itself when nothing changed"""
    places = sarc_files(b)
    out = bytearray(b)
    changed = {}
    for name in names:
        s, e = places[name]
        new, keys = edits(name, b[s:e])
        if keys:
            if len(new) != e - s:
                raise ValueError("%s: its size changed" % name)
            out[s:e] = new
            changed[name] = keys
    return (bytes(out), changed) if changed else (b, {})


def dry_weathers(files):
    """The weathers that rain, made dry ({name: BYML bytes} of WorldMgr/ResWeatherInfluenceParam): {name: (new bytes, keys
    changed)} of those changed"""
    roots = {n: byml_root(b) for n, b in files.items()}
    roots = {n: r for n, r in roots.items() if r is not None}
    clear = files.get(DEFAULT_WEATHER)
    clear_effect = byml_value(clear, roots[DEFAULT_WEATHER], "WeatherEffect") if clear is not None and DEFAULT_WEATHER in roots else None
    rain_effects = {byml_value(files[n], r, "WeatherEffect") for n, r in roots.items() if byml_value(files[n], r, "IsRain") is True}
    rain_effects.discard(None)
    rain_effects.discard(clear_effect)
    out = {}
    for n, r in roots.items():
        if n == DEFAULT_WEATHER:
            continue
        rains = byml_value(files[n], r, "IsRain") is True or byml_value(files[n], r, "WeatherEffect") in rain_effects
        if not rains:
            continue
        edits = {"IsRain": False, "RainExposureRate": 0.0}
        if clear_effect is not None:
            edits["WeatherEffect"] = clear_effect
        new, keys = edit_byml(files[n], edits)
        if keys:
            out[n] = (new, keys)
    return out


def no_effect(b):
    """(Foliage Off) an ELinkParam whose UserName names no ELink user: "EftLoc_..." made "NoLeaf_..." in place, in the
    string table (the file's size and its other strings as they were). (bytes, keys changed)"""
    root = byml_root(b)
    if root is None:
        return b, []
    e, entries = root
    if entries.get("UserName", (None,))[0] != T_STRING:
        return b, []
    index = struct.unpack_from(e + "I", b, entries["UserName"][1])[0]
    strs_at = struct.unpack_from(e + "I", b, 8)[0]
    if not strs_at or strs_at + 4 > len(b) or b[strs_at] != 0xC2:
        return b, []
    count = int.from_bytes(b[strs_at + 1:strs_at + 4], "little" if e == "<" else "big")
    if index >= count or strs_at + 8 + 4 * index > len(b):
        return b, []
    at = strs_at + struct.unpack_from(e + "I", b, strs_at + 4 + 4 * index)[0]
    old, new = NO_EFFECT
    if b[at:at + len(old)] != old:
        return b, []
    out = bytearray(b)
    out[at:at + len(new)] = new
    return bytes(out), ["UserName"]


def leafless_packs(romfs, dictionary):
    """(Foliage Off) {Pack/Actor/<actor>.pack.zs: the SARC with its ELinkParam's user named away} for each falling-leaf
    effect actor of FALLING_LEAVES the game has"""
    folder = os.path.join(romfs, *ACTOR_DIR.split("/"))
    out = {}
    names = sorted(os.listdir(folder)) if os.path.isdir(folder) else []
    for f in names:
        if not f.endswith(".pack.zs") or not FALLING_LEAVES.match(f[:-len(".pack.zs")]):
            continue
        rel = ACTOR_DIR + "/" + f
        pack = read_pack(romfs, rel, dictionary)
        inside = [n for n in sarc_files(pack) if n.startswith(ELINK_DIR) and n.endswith(".bgyml")]
        new, changed = edit_pack(pack, inside, lambda name, b: no_effect(b))
        if changed:
            out[rel] = new
    return out


def make(romfs, out, log=print):
    """Writes the variants' files under out; {variant: [the game's paths written]}"""
    dictionary = pack_dictionary(romfs)
    written = {v: [] for v in list(FOLIAGE) + [RAIN_OFF]}
    # (the places' settings, loose in the romfs)
    loose = os.path.join(romfs, *FOLIAGE_DIR.split("/"))
    names = sorted(n for n in os.listdir(loose) if n.endswith(".bgyml")) if os.path.isdir(loose) else []
    for n in names:
        with open(os.path.join(loose, n), "rb") as f:
            game = f.read()
        for variant, edits in FOLIAGE.items():
            new, keys = edit_byml(game, edits)
            if keys:
                write_file(out, variant, FOLIAGE_DIR + "/" + n, new, False)
                written[variant].append(FOLIAGE_DIR + "/" + n)
    # (the same settings in the foliage pack, and the places only it has)
    if os.path.isfile(os.path.join(romfs, *FOLIAGE_PACK.split("/"))):
        pack = read_pack(romfs, FOLIAGE_PACK, dictionary)
        inside = [n for n in sarc_files(pack) if n.startswith(FOLIAGE_DIR + "/") and n.endswith(".bgyml")]
        for variant, edits in FOLIAGE.items():
            new, changed = edit_pack(pack, inside, lambda name, b, e=edits: edit_byml(b, e))
            if changed:
                write_file(out, variant, FOLIAGE_PACK, new, True)
                written[variant].append(FOLIAGE_PACK)
                log("scenes: %s: %s: %d places' settings changed" % (variant, FOLIAGE_PACK, len(changed)))
    for variant in FOLIAGE:
        log("scenes: %s: %d loose places' settings of %d changed" % (variant, sum(1 for p in written[variant] if p != FOLIAGE_PACK), len(names)))
    # (Foliage Off: the falling leaves' effect actors)
    leaves = leafless_packs(romfs, dictionary)
    for rel, new in sorted(leaves.items()):
        write_file(out, "foliage-off", rel, new, True)
        written["foliage-off"].append(rel)
    log("scenes: foliage-off: falling leaves left out: %s" % (", ".join(r.split("/")[-1][:-len(".pack.zs")] for r in sorted(leaves))
                                                          or "none in these game files"))
    # (the weathers)
    if os.path.isfile(os.path.join(romfs, *ENV_PACK.split("/"))):
        pack = read_pack(romfs, ENV_PACK, dictionary)
        places = sarc_files(pack)
        weathers = {n: pack[s:e] for n, (s, e) in places.items() if n.startswith(WEATHER) and n.endswith(".bgyml")}
        dried = dry_weathers(weathers)
        new, changed = edit_pack(pack, list(dried), lambda name, b: dried[name])
        if changed:
            write_file(out, RAIN_OFF, ENV_PACK, new, True)
            written[RAIN_OFF].append(ENV_PACK)
        log("scenes: %s: %s" % (RAIN_OFF, ", ".join("%s (%s)" % (n[len(WEATHER):].split(".")[0], ", ".join(k)) for n, k in sorted(changed.items()))
                                 or "no weather that rains"))
    return written


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--romfs", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    written = make(a.romfs, a.out)
    if not any(written.values()):
        print("scenes: nothing to change in these game files", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
