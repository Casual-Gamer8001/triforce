"""NetPlay's enemies: twin placements share one key (host/netplay_mob_twins.h, scripts/netplay/mob_twins.py, host/netplay_mobs.c
twin_key; no game).

The same enemy can be placed twice or more at one spot of a map, one made at a time by the map's own logic or a Presence flag:
Death Mountain Trail's child Tektite01-03, one group or the other by the side Link came into the trail from
(DeathMountainTrail_Child_Prefab_84f0 on the four MountainTrail_ArriveFrom* flags). Two games that made different twins of one
enemy gave it different keys (its placement's hash), so its owner, its copy and its death never matched (the lab, 12-10: a
Tektite killed in one game, b831e8ff4281c5bb, was 498f0c196db7b2d2 in the joiner's). Here:
  - the table is sorted by hash with no hash twice, maps no hash to itself, and each key is a group's smallest hash (no key is
    itself mapped);
  - the trail's child Tektite01-04 twins map as the game's Banc pairs them;
  - twin_key, built from host/netplay_mobs.c with a stand-in for hos.h, gives each twin its key and any other hash itself, and
    hash_of uses it (but not for 0 and ~0, no placement).

python -I -B tests/test_netplay_mob_twins.py [--cc gcc]
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "gcc"]
ROOT = Path(__file__).resolve().parents[1]
HOST = ROOT / "host"
failures = []

# (Death Mountain Trail's child Tektites in the game's Banc: Tektite01 to 04, each placed twice at one spot)
TRAIL_PAIRS = ((0xb831e8ff4281c5bb, 0x498f0c196db7b2d2), (0x1c14d73d90a28b79, 0xba54d3d381b69858),
               (0x8add6f0553f419f3, 0xfb001650712f186a), (0x949ba17bbf33e0f6, 0xd11af6a7136a7ebc))


def check(ok, what):
    if not ok:
        failures.append(what)
        print("FAIL:", what)


def table():
    text = (HOST / "netplay_mob_twins.h").read_text(encoding="utf-8")
    return [(int(a, 16), int(b, 16)) for a, b in re.findall(r"\{0x([0-9a-f]{16})ULL, 0x([0-9a-f]{16})ULL\}", text)]


HARNESS = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "netplay_mob_twins.h"
#include "twin_key.inc"
int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        unsigned long long h = strtoull(argv[i], NULL, 16);
        printf("%016llx %016llx\n", h, (unsigned long long)twin_key(h));
    }
    return 0;
}
'''


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default=os.environ.get("CC", "gcc"))
    args = p.parse_args()
    rows = table()
    hashes = [h for h, _ in rows]
    check(len(rows) > 0, "host/netplay_mob_twins.h has no twins")
    check(hashes == sorted(hashes) and len(set(hashes)) == len(hashes), "the twins are not ascending by hash, or one is there twice")
    check(all(h != k for h, k in rows), "a twin maps to itself")
    check(not set(k for _, k in rows) & set(hashes), "a key is itself mapped (not its group's smallest)")
    check(all(k < h for h, k in rows), "a twin's key is not smaller than it (not its group's smallest)")
    m = dict(rows)
    for a, b in TRAIL_PAIRS:
        lo, hi = min(a, b), max(a, b)
        check(m.get(hi) == lo and lo not in m, "the trail's twins %016x and %016x do not share the key %016x" % (a, b, lo))

    src = (HOST / "netplay_mobs.c").read_text(encoding="utf-8")
    check('#include "netplay_mob_twins.h"' in src, "host/netplay_mobs.c does not include the twins")
    fn = re.search(r"static uint64_t twin_key\(uint64_t h\) \{.*?\n\}\n", src, re.S)
    hof = re.search(r"static uint64_t hash_of\(uint64_t actor\) \{.*?\n\}\n", src, re.S)
    check(fn is not None, "host/netplay_mobs.c has no twin_key")
    check(hof is not None and "twin_key(h)" in hof.group(0) and "h != ~0ULL" in hof.group(0),
          "hash_of does not give a placement's twin its key (or maps 0 / ~0)")
    if fn:
        with tempfile.TemporaryDirectory(prefix="netplay-twins-") as t:
            (Path(t) / "twin_key.inc").write_text(fn.group(0), encoding="utf-8")
            (Path(t) / "main.c").write_text(HARNESS, encoding="utf-8")
            exe = Path(t) / ("twins.exe" if os.name == "nt" else "twins")
            build = subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-I", str(HOST), "-I", t, str(Path(t) / "main.c"), "-o", str(exe)],
                                   capture_output=True, text=True)
            if build.returncode:
                print(build.stdout + build.stderr)
            check(build.returncode == 0, "the twin_key harness did not compile")
            if build.returncode == 0:
                probe = [h for h, _ in rows[:5]] + [k for _, k in rows[:3]] + [0x1234567890abcdef] + [x for pair in TRAIL_PAIRS for x in pair]
                run = subprocess.run([str(exe)] + ["%016x" % h for h in probe], capture_output=True, text=True)
                got = dict((int(a, 16), int(b, 16)) for a, b in (l.split() for l in run.stdout.split("\n") if l.strip()))
                for h in probe:
                    want = m.get(h, h)
                    check(got.get(h) == want, "twin_key(%016x) gave %s, not %016x" % (h, "%016x" % got[h] if h in got else "nothing", want))
    if failures:
        print("FAILED: %d" % len(failures))
        sys.exit(1)
    print("PASS: netplay mob twins: %d twins in the table, sorted, each to its group's smallest; the trail's Tektites paired as the Banc "
          "has them; twin_key and hash_of give them one key" % len(rows))


if __name__ == "__main__":
    main()
