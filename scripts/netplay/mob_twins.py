#!/usr/bin/env python3
"""((Triforce) NetPlay's enemies) twin placements: the same enemy placed twice or more at the same spot in one map, one of them
made at a time by the map's own logic or a Presence flag (Death Mountain Trail's child Tektite01-03, one group or the other by
the side Link came in from: DeathMountainTrail_Child_Prefab_84f0; Zora River's Blue Tektite by ZoraRiver_ArriveFromZoraDomain;
Gerudo Training Ground's and Ganon's Castle's Wolfos; the Sacred Forest Meadow's Mad Scrubs). Two games that made different
twins of one enemy gave it different keys (its placement's hash), so its owner, its copy and its death never matched (the lab,
12-10). Each twin's key becomes its group's smallest hash (host/netplay_mobs.c hash_of).

Twins: in one map and age (its Static and Dynamic Banc files together), placements of the same enemy (Gyaml Enemy_...) with the
same instance Name within 2 m, or with no Name within 5 cm. Writes host/netplay_mob_twins.h (ascending by hash).

  python scripts/netplay/mob_twins.py <romfs>
"""
import math
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path[:0] = [os.path.join(ROOT, "scripts", "netplay"), os.path.join(ROOT, "scripts", "add_anims"), os.path.join(ROOT, "nx2")]
import add_anims  # noqa: E402
import byml  # noqa: E402

NAMED_M = 2.0
UNNAMED_M = 0.05


def f32(v):
    return float(getattr(v, "value", v))


def placements(romfs):
    """{map: [(gyaml, name, (x, y, z), hash)]} of every Enemy_ placement with a hash"""
    rom = add_anims.Romfs(romfs)
    maps = {}
    for folder in sorted(os.listdir(os.path.join(romfs, "Banc"))):
        d = os.path.join(romfs, "Banc", folder)
        if not os.path.isdir(d):
            continue
        for f in sorted(os.listdir(d)):
            if not f.endswith(".bcett.byml.zs"):
                continue
            base = f.split(".")[0]
            m = base.rsplit("_", 1)[0] if base.endswith(("_Static", "_Dynamic")) else base
            root = byml.read(rom.read("Banc/%s/%s" % (folder, f), b"bcett.byml.zsdic"))[0]
            for a in root.get("Actors", []) if isinstance(root, dict) else []:
                g = str(a.get("Gyaml", ""))
                if not g.startswith("Enemy_") or not isinstance(a.get("Hash"), int):
                    continue
                t = a.get("Translate") or [0, 0, 0]
                maps.setdefault(m, []).append((g, str(a.get("Name", "")), tuple(f32(x) for x in t), a["Hash"]))
    return maps


def twin_groups(maps):
    """[(map, [placement...])], each a group of two or more twins"""
    groups = []
    for m, acts in sorted(maps.items()):
        taken = set()
        for i, (g, n, t, h) in enumerate(acts):
            if i in taken:
                continue
            grp = [i]
            for j in range(i + 1, len(acts)):
                g2, n2, t2, h2 = acts[j]
                if j in taken or g2 != g or h2 == h:
                    continue
                d = math.dist(t, t2)
                if (n and n == n2 and d < NAMED_M) or (not n and not n2 and d < UNNAMED_M):
                    grp.append(j)
            if len(grp) > 1:
                taken.update(grp)
                groups.append((m, [acts[k] for k in grp]))
    return groups


def table(groups):
    """sorted [(hash, key)]: each twin but its group's smallest, to that smallest"""
    out = {}
    for _, grp in groups:
        key = min(p[3] for p in grp)
        for p in grp:
            if p[3] != key:
                out[p[3]] = key
    return sorted(out.items())


def main():
    groups = twin_groups(placements(sys.argv[1]))
    rows = table(groups)
    lines = ["/* ((Triforce) NetPlay's enemies) twin placements: the same enemy at the same spot of one map, one made at a time by the",
             "   map's own logic or a Presence flag; each twin's placement hash and its group's key, the group's smallest hash (generated",
             "   by scripts/netplay/mob_twins.py from the supported build's Banc files; ascending by hash). %d groups in %d maps */" % (
                 len(groups), len({m for m, _ in groups})),
             "static const struct { uint64_t hash, key; } mob_twins[] = {"]
    lines += ["    {0x%016xULL, 0x%016xULL},   /* %s */" % (h, k, next(f"{m} {g[0][0]} {g[0][1] or '(unnamed)'}" for m, g in groups
                                                                 if any(p[3] == h for p in g))) for h, k in rows]
    lines.append("};")
    with open(os.path.join(ROOT, "host", "netplay_mob_twins.h"), "w", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    print("mob_twins: %d groups in %d maps, %d twins mapped" % (len(groups), len({m for m, _ in groups}), len(rows)))


if __name__ == "__main__":
    main()
