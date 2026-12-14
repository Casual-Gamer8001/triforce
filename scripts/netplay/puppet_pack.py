"""NetPlay's puppets: the actors that show the other players, made at build time from this game's own Link: python
puppet_pack.py <out> --romfs <romfs>

Each age's puppet (NetPuppet_Adult, NetPuppet_Child) is an actor pack of its own: an ActorParam that is Link's (Player_<Age>
over Player_Base) with only what draws, wears and sounds him (his model, bone binds, equipment, sound; no AS nor animations:
a puppet is posed by its player's skeleton, host/netplay_skel.c), none of what makes him the player (input, camera, physics,
life, AI, the Player name); with the shared defaults a simple actor has. Beside it, the component files it names that Link's
pack holds (add_anims' when it made one). Each puppet gets its rows in RSDB/ActorInfo (Link's, as an unnamed actor drawn at
any distance) and RSDB/GameActorInfo, and room in the size table. Output: <out>/netplay/romfs (host/mods.c serves it over
add_anims' and under the texts; host/netplay_puppet.c makes the actors)."""
import argparse
import os
import shutil
import sys

import zstandard

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path[:0] = [HERE, os.path.join(ROOT, "scripts", "add_anims"), os.path.join(ROOT, "nx2"), os.path.join(ROOT, "scripts", "vr_text")]
import add_anims  # noqa: E402
import byml  # noqa: E402
import sarc  # noqa: E402

PUPPET = "NetPuppet_%s"
KEEP = ("ModelInfoRef", "ModelBindRef", "BoneBindRef", "LODRef",
        "LocalDepthShadowRef", "EquipmentUserRef", "SLinkRef", "SoundFootStepRef", "ELinkRef", "XLinkRef")   # (XLinkRef: Link's
# property table, which his effects' choices read: with the plain one they end at once)
DEFAULTS = {
    "ActorLogicNodeRef": "Work/Logic/NodeDefinition/Node/ActorLogicSimpleActor.aidefn",
    "PreActorSettingRef": "?ActorSystem/PreActorSetting/ActorOnly.game__actor__PreActorSetting.bgyml",
    "SystemSetting": "?ActorSystem/ActorSystemSetting/GameActorDefault.engine__actor__ActorSystemSetting.bgyml",
    "WorldInfoRef": "?Component/WorldInfoParam/Default.game__component__WorldInfoParam.bgyml",
    "XLinkRef": "?Component/XLink/ActorBasic.engine__component__XLinkParam.bgyml",
}
ACTOR_PARAM = "Actor/%s.engine__actor__ActorParam.bgyml"
MODEL_INFO = "Component/ModelInfo/%s.engine__component__ModelInfo.bgyml"
GENS = "abc"   # (host/netplay_chars.c GENS: the characters a slot can show in one run)
GEAR_VARIANTS = 4   # (host/netplay_chars.c GEAR_VARIANTS: the characters whose own gear one run shows)
GEAR_PREFIXES = ("Weapon_", "Armor_")
ACTOR_INFO = "RSDB/ActorInfo.Product.111.rstbl.byml"
GAME_ACTOR_INFO = "RSDB/GameActorInfo.Product.111.rstbl.byml"
POUCH_ACTOR_INFO = "RSDB/PouchActorInfo.Product.111.rstbl.byml"   # (a gear piece's kind, its sheath: the equip reads it)
POUCH_ITEM_KEYS = ("AssignableItem", "MaxNumGameData", "BottleItem", "SmallBagActor", "IsAbleToGetBagIfGet", "PouchStockable")


def fail(msg):
    raise SystemExit("puppet_pack: " + msg)


def unpack(path, rom, rel, which=b"zs.zsdic"):
    """a .zs file: ours (zstd with no dictionary) when path is given and there, else the game's"""
    if path and os.path.exists(path):
        with open(path, "rb") as f:
            return zstandard.ZstdDecompressor().decompressobj().decompress(f.read())
    return rom.read(rel, which)


def as_path(ref):
    """a component's reference as the pack names the file: '?X' and 'Work/X.gyml' are X.bgyml"""
    if not isinstance(ref, str):
        return None
    p = ref[1:] if ref.startswith("?") else ref
    if p.startswith("Work/"):
        p = p[5:]
    return p[:-5] + ".bgyml" if p.endswith(".gyml") else p


def referenced(data):
    """every string in a BYML file"""
    try:
        root, _ = byml.read(data)
    except ValueError:
        return []
    out, todo = [], [root]
    while todo:
        v = todo.pop()
        if isinstance(v, dict):
            todo += list(v.values())
        elif isinstance(v, list):
            todo += v
        elif isinstance(v, str):
            out.append(v)
    return out


def puppet(age, player_files):
    """(the puppet's pack files, the ActorParam's own name)"""
    name = PUPPET % age
    own = player_files.get(ACTOR_PARAM % ("Player_" + age))
    base = player_files.get(ACTOR_PARAM % "Player_Base")
    if not own or not base:
        fail("Link's %s pack has no ActorParam for Player_%s or Player_Base" % (age, age))
    params, version = byml.read(base)
    components = dict(params.get("Components", {}))
    own_params, _ = byml.read(own)
    components.update(own_params.get("Components", {}))
    kept = {k: components[k] for k in KEEP if k in components}
    missing = sorted(set(KEEP) - set(kept))
    if missing:
        fail("Link's %s ActorParam has no %s" % (age, ", ".join(missing)))
    kept.update({k: v for k, v in DEFAULTS.items() if k not in kept})
    files = {ACTOR_PARAM % name: byml.write({"Components": kept}, version)}
    todo = [as_path(v) for v in kept.values()]
    while todo:   # (the component files Link's pack holds, and the ones they name in turn)
        p = todo.pop()
        if not p or p in files or p not in player_files:
            continue
        files[p] = player_files[p]
        if p.endswith(".bgyml"):
            todo += [as_path(s) for s in referenced(player_files[p])]
    return files, name


def slot_actors(name):
    """a puppet's actor for each player slot (host/netplay_puppet.c SLOTS, NP_MAX_PLAYERS + 1) and generation: a character's
    puppet (host/netplay_chars.c), a slot's own model by name"""
    with open(os.path.join(ROOT, "host", "netplay_proto.h"), encoding="utf-8") as f:
        players = int(next(line.split()[2] for line in f if line.startswith("#define NP_MAX_PLAYERS ")))
    return ["%s_%02d%s" % (name, slot, gen) for slot in range(players + 1) for gen in GENS]


def gear_rows(tables, size_t, sizes):
    """a character's own gear (host/netplay_chars.c hos_netplay_char_gear): for each gear actor (GEAR_PREFIXES) GEAR_VARIANTS rows
    NetGear<v>_<row>, copies of its own (the model the game's, as the puppets' rows: naming the variant's own, a model not there
    at the start, the actor was refused; its pack's ModelInfo names it); room in the size table for their ActorParam and
    ModelInfo"""
    actor = {r["__RowId"]: r for r in tables[ACTOR_INFO]}
    game = {r["__RowId"]: r for r in tables[GAME_ACTOR_INFO]}
    pouch = {r["__RowId"]: r for r in tables[POUCH_ACTOR_INFO]}
    added = 0
    for row_id in sorted(actor):
        if not row_id.startswith(GEAR_PREFIXES):
            continue
        ap = max(add_anims.restbl_entry(size_t, ACTOR_PARAM % row_id), 16 << 10) + (4 << 10)
        for v in range(1, GEAR_VARIANTS + 1):
            name = "NetGear%d_%s" % (v, row_id)
            if name in actor:
                continue
            row = {k: x for k, x in actor[row_id].items() if k not in ("ActorName", "ELinkUserName")}   # (as the puppets' rows)
            row["__RowId"] = name
            tables[ACTOR_INFO].append(row)
            g = dict(game.get(row_id, {}))
            g["__RowId"] = name
            tables[GAME_ACTOR_INFO].append(g)
            if row_id in pouch:   # (a piece the equip looks up there: a shield's kind; without it the piece was not made)
                # (not what names the item it is: the menu takes the first row of an AssignableItem, and the copies sort first, so
                # the Deku Stick, Slingshot, Boomerang, Bow, Hammer and bottles were none of the player's own)
                pr = {k: x for k, x in pouch[row_id].items() if k not in POUCH_ITEM_KEYS}
                pr["__RowId"] = name
                tables[POUCH_ACTOR_INFO].append(pr)
            sizes[ACTOR_PARAM % name] = ap
            # (the game's own ModelInfo's room, 8 KB at least: on 4 KB the shield's (the game's 5384) did not parse and the actor was dropped)
            sizes[MODEL_INFO % name] = max(add_anims.restbl_entry(size_t, MODEL_INFO % row_id), 8 << 10)
            added += 1
    for rel in (ACTOR_INFO, GAME_ACTOR_INFO, POUCH_ACTOR_INFO):
        tables[rel].sort(key=lambda r: r["__RowId"].encode())
    print("puppet_pack: %d gear variant rows" % added, flush=True)


def table_rows(age, rows, name, kind):
    """the table's rows with the puppet's added in order (ActorInfo: Link's own row, unnamed, drawn and run at any
    distance, no core level; GameActorInfo: its id alone)"""
    if any(r.get("__RowId") == name for r in rows):
        return rows
    if kind == "actor":
        player = next((r for r in rows if r.get("__RowId") == "Player_" + age), None)
        if player is None:
            fail("ActorInfo has no Player_%s row" % age)
        row = {k: v for k, v in player.items() if k != "ActorName"}   # (Link's effect user kept: the revive swirl plays on a fallen body)
        row["__RowId"], row["CalcRadius"], row["CoreUsedLevel"] = name, byml.F32.of(100000.0), byml.Int(0)
    else:
        row = {"__RowId": name}
    out = rows + [row]
    out.sort(key=lambda r: r["__RowId"].encode())
    return out


def pack(data):
    return zstandard.ZstdCompressor(level=19, write_content_size=True).compress(data)


# (host/netplay_shots.c) another player's thrown things that the game's own actor cannot show here, as model-only stand-ins made
# from the thing's own pack: its model and LOD (and the listed components), with the shared defaults a simple actor has; no
# physics, life, attack or AI. As Squadala's co-op mod makes them (github.com/daurosk/oot-remake-multiplayer, tools/puppet_pack/
# build.py STAND_INS, GPL-3.0-or-later): a bomb in its thrower's hands (the game's own bomb, placed there each frame, fell out of
# them between frames), with its animations for the fuse's blink; a thrown boomerang (the game's own homed on and hit this
# game's enemies)
STAND_INS = (("Item_Bomb", "NetShot_Bomb", ("ASRef", "ASInfoRef", "AnimationRef")),
             ("Weapon_Boomerang", "NetShot_Boomerang", ()),
             ("FaroreWindWarpPoint", "NetFx_ReviveHum", ("SLinkRef",), "sound"))
# (NetFx_ReviveHum, host/netplay_sound.c: a fallen player's beacon, the Farore's Wind warp point's hum; no model, its sound user
# alone)
STAND_IN_KEEP = ("ModelInfoRef", "LODRef")
STAND_IN_DROP_INFO = ("ActorName", "ELinkUserName", "SLinkUserName")


def actor_param_chain(files, actor):
    """[(path, params, version)] of an actor's ActorParam and its $parent chain in its pack, the actor's first"""
    out, path, seen = [], ACTOR_PARAM % actor, set()
    while path and path in files and path not in seen:
        seen.add(path)
        params, version = byml.read(files[path])
        out.append((path, params, version))
        parent = params.get("$parent") if isinstance(params, dict) else None
        path = as_path(parent) if parent else None
    return out


def stand_in(source, name, extra, src_files, sound=False):
    """(the stand-in's pack files, its ActorParam chain's paths in the source pack)"""
    chain = actor_param_chain(src_files, source)
    if not chain:
        fail("%s's pack has no ActorParam" % source)
    components = {}
    for _, params, _ in reversed(chain):   # (the child's win)
        components.update(params.get("Components", {}))
    if "ModelInfoRef" not in components and not sound:
        fail("%s's ActorParam has no ModelInfoRef" % source)
    kept = {k: components[k] for k in STAND_IN_KEEP + tuple(extra) if k in components}
    kept.update(DEFAULTS)
    files = {ACTOR_PARAM % name: byml.write({"Components": kept}, chain[0][2])}
    todo = [as_path(v) for v in kept.values()]
    while todo:   # (the component files the source's pack holds, and the ones they name in turn)
        p = todo.pop()
        if not p or p in files or p not in src_files:
            continue
        files[p] = src_files[p]
        if p.endswith(".bgyml"):
            todo += [as_path(s) for s in referenced(src_files[p])]
    return files, [p for p, _, _ in chain]


def stand_in_rows(tables, source, name, sound=False):
    """the stand-in's rows: ActorInfo the source's, less its name, effect and sound users, run and drawn at any distance, no core
    level (as the puppets'); GameActorInfo its id alone. 0: the source has no row"""
    if any(r.get("__RowId") == name for r in tables[ACTOR_INFO]):
        return 1
    src = next((r for r in tables[ACTOR_INFO] if r.get("__RowId") == source), None)
    if src is None:
        return 0
    row = {k: v for k, v in src.items() if k not in STAND_IN_DROP_INFO or (sound and k == "SLinkUserName")}
    row["__RowId"], row["CalcRadius"], row["CoreUsedLevel"] = name, byml.F32.of(100000.0), byml.Int(0)
    tables[ACTOR_INFO] = sorted(tables[ACTOR_INFO] + [row], key=lambda r: r["__RowId"].encode())
    tables[GAME_ACTOR_INFO] = sorted(tables[GAME_ACTOR_INFO] + [{"__RowId": name}], key=lambda r: r["__RowId"].encode())
    return 1


def main():
    a = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    a.add_argument("out")
    a.add_argument("--romfs", required=True)
    a = a.parse_args()
    rom = add_anims.Romfs(a.romfs)
    over = os.path.join(a.out, "add_anims", "romfs")   # (add_anims' files, where it made them: Link's pack with its clips)
    out = os.path.join(a.out, "netplay", "romfs")
    shutil.rmtree(os.path.join(a.out, "netplay"), ignore_errors=True)
    tables = {}
    for rel in (ACTOR_INFO, GAME_ACTOR_INFO, POUCH_ACTOR_INFO):
        tables[rel], _ = byml.read(unpack(None, rom, rel + ".zs"))
    name_t, size_t = add_anims.size_table_base(a.out, a.romfs, [over])
    sizes, written = {}, {}
    for age in ("Adult", "Child"):
        rel = "Pack/Actor/Player_%s.pack.zs" % age
        player_files = sarc.files(unpack(os.path.join(over, *rel.split("/")), rom, rel, b"pack.zsdic"))
        files, name = puppet(age, player_files)
        built = sarc.build(files)
        written["Pack/Actor/%s.pack.zs" % name] = pack(built)
        sizes["Pack/Actor/%s.pack" % name] = add_anims.room(len(built))
        # (the ActorParam is parsed in a heap of its entry's size: it holds Link's and Player_Base's together)
        ap = sum(add_anims.restbl_entry(size_t, ACTOR_PARAM % n) for n in ("Player_" + age, "Player_Base"))
        sizes[ACTOR_PARAM % name] = max(ap, len(files[ACTOR_PARAM % name])) + (4 << 10)
        tables[ACTOR_INFO] = table_rows(age, tables[ACTOR_INFO], name, "actor")
        tables[GAME_ACTOR_INFO] = table_rows(age, tables[GAME_ACTOR_INFO], name, "game")
        mi = max(add_anims.restbl_entry(size_t, MODEL_INFO % "Player"), 4 << 10)
        for slot_name in slot_actors(name):   # (rows and room alone: host/netplay_chars.c makes their packs while the game runs)
            tables[ACTOR_INFO] = table_rows(age, tables[ACTOR_INFO], slot_name, "actor")
            tables[GAME_ACTOR_INFO] = table_rows(age, tables[GAME_ACTOR_INFO], slot_name, "game")
            sizes[ACTOR_PARAM % slot_name] = sizes[ACTOR_PARAM % name]
            sizes[MODEL_INFO % slot_name] = mi
        print("puppet_pack: %s: %d files, %d slot actors" % (name, len(files), len(slot_actors(name))), flush=True)
    gear_rows(tables, size_t, sizes)
    for source, name, extra, *kind in STAND_INS:   # (host/netplay_shots.c's stand-ins; a romfs without the source has none)
        sound = kind == ["sound"]
        rel = "Pack/Actor/%s.pack.zs" % source
        try:
            src_files = sarc.files(unpack(None, rom, rel, b"pack.zsdic"))
        except Exception as e:   # (not in this romfs: the copies go without it)
            print("puppet_pack: %s: no %s here (%s): left out" % (name, rel, e), flush=True)
            continue
        if not stand_in_rows(tables, source, name, sound):
            print("puppet_pack: %s: ActorInfo has no %s row: left out" % (name, source), flush=True)
            continue
        try:
            files, chain = stand_in(source, name, extra, src_files, sound)
        except (Exception, SystemExit) as e:   # (the puppets are built still: the copies go without it)
            tables[ACTOR_INFO] = [r for r in tables[ACTOR_INFO] if r.get("__RowId") != name]
            tables[GAME_ACTOR_INFO] = [r for r in tables[GAME_ACTOR_INFO] if r.get("__RowId") != name]
            print("puppet_pack: %s: %s: left out" % (name, e), flush=True)
            continue
        built = sarc.build(files)
        written["Pack/Actor/%s.pack.zs" % name] = pack(built)
        sizes["Pack/Actor/%s.pack" % name] = add_anims.room(len(built))
        # (parsed in a heap of its entry's size: the source's chain's together, as Squadala sizes theirs (its issue 111))
        ap = sum(add_anims.restbl_entry(size_t, p) for p in chain)
        sizes[ACTOR_PARAM % name] = max(ap, len(files[ACTOR_PARAM % name])) + (4 << 10)
        print("puppet_pack: %s (from %s): %d files" % (name, source, len(files)), flush=True)
    for rel, rows in tables.items():
        data = byml.write(rows, 7)
        written[rel + ".zs"] = pack(data)
        sizes[rel] = max(add_anims.restbl_entry(size_t, rel), len(data)) + len(data) // 16 + (4 << 10)
    written["System/Resource/" + name_t] = pack(add_anims.restbl_raise(size_t, sizes))
    for rel, data in written.items():
        dst = os.path.join(out, *rel.split("/"))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(dst, "wb") as f:
            f.write(data)


if __name__ == "__main__":
    main()
