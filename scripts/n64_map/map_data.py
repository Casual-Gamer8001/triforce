"""The N64 menu's Map page's dungeon data (gpu/vk/vk_menu.cpp draw_n64_map), made from the player's own game at build time:
python map_data.py <game folder> --romfs <romfs>  ->  <game folder>/n64_map/dungeons.txt

From the game's map screen's own data (Banc/BancBasedResource/MapParam): for each dungeon with floor maps, its floors (level,
height), its chests (level, world x z, the save's key: opened when set), its boss's mark (level, x z: the game's own, its door;
then the boss room's middle), each room's ways in (room, x y z). The world to map fit is the renderer's (kDungeonFits).
Nothing of the game's is kept in the repository."""
import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path[:0] = [os.path.join(ROOT, "scripts", "add_anims"), os.path.join(ROOT, "scripts", "text_tweak"), os.path.join(ROOT, "nx2")]
import add_anims  # noqa: E402
import byml_dump  # noqa: E402

DUNGEONS = ("InsideTheDekuTree", "DodongoCavern", "InsideJabuJabuBelly", "ForestTemple", "FireTemple", "WaterTemple",
            "ShadowTemple", "SpiritTemple", "BottomOfTheWell", "IceCavern")


def main():
    a = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    a.add_argument("out")
    a.add_argument("--romfs", required=True)
    a = a.parse_args()
    rom = add_anims.Romfs(a.romfs)
    mp = byml_dump.parse(rom.read("Banc/BancBasedResource/MapParam.byml.zs"))
    lines = []
    for dn in DUNGEONS:
        d = mp.get(dn)
        if not d:
            continue
        mn, floors = int(d["MinFloor"]), d.get("Floor", [])
        lines.append("D %s %d %d" % (dn, mn, len(floors)))
        for fi, fl in enumerate(floors):
            lv = mn + fi
            lines.append("F %d %.3f" % (lv, float(fl["TransY"])))
            for t in fl.get("TBox", []):
                x, _, z = (float(v) for v in t["Trans"])
                lines.append("C %d %.3f %.3f %d" % (lv, x, z, int(t["InstanceID"])))
        rooms, boss = d.get("Room", []), int(d.get("BossRoomId", -1))
        for ri, r in enumerate(rooms):   # (each room's ways in: the last one Link came through, host/oot_map.c)
            for e in r.get("Entrance", []):
                x, y, z = (float(v) for v in e["Trans"])
                lines.append("E %d %.3f %.3f %.3f" % (ri, x, y, z))
        if 0 <= boss < len(rooms):   # (the boss's mark: its floor's Facility of IconType 0 (its door), towards the room's middle)
            cx, _, cz = (float(v) for v in rooms[boss]["CenterTrans"])
            marks = [(mn + fi, f) for fi, fl in enumerate(floors) for f in fl.get("Facility", []) if int(f.get("IconType", -1)) == 0]
            for lv, f in marks:
                x, _, z = (float(v) for v in f["Trans"])
                lines.append("R %d %.3f %.3f %.3f %.3f" % (lv, x, z, cx, cz))
            if not marks:
                for lv in rooms[boss].get("Floor", []):
                    lines.append("R %d %.3f %.3f %.3f %.3f" % (int(lv), cx, cz, cx, cz))
    folder = os.path.join(a.out, "n64_map")
    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(folder, "dungeons.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    print("n64_map: %d dungeons, %d chests" % (sum(1 for x in lines if x[0] == "D"), sum(1 for x in lines if x[0] == "C")), flush=True)


if __name__ == "__main__":
    main()
