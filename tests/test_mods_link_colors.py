"""((Triforce, 12-04) host/mods.c: a file another mod carries stays that mod's when the launcher's "~Link colors" (the Character
tab's, sorted last) carries it too; "~Link colors" still adds the files no other mod has, and two ordinary mods keep the later
one as before. Builds host/mods.c's table (Entry, hash_str, link_colors_path, put) cut from the source:
python tests/test_mods_link_colors.py [--cc <compiler>]"""
import argparse, os, re, shutil, subprocess, sys, tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

MAIN = r"""
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#define _strdup strdup
#endif
%s
static const char *host_of(const char *key) {
    for (size_t i = 0; i < table_cap; i++) if (table[i].key && !strcmp(table[i].key, key)) return table[i].host;
    return "";
}
int main(void) {
    int fails = 0;
    put("model/player_adult.player_adult.bfres.zs", "D:/g/mods/01-Playable Linkle/romfs/Model/Player_Adult.Player_Adult.bfres.zs", 10, 0);
    put("model/player_adult.player_adult.bfres.zs", "D:/g/mods/~Link colors/romfs/Model/Player_Adult.Player_Adult.bfres.zs", 11, 0);
    put("tex/mt_vest_player_adult_alb.bntx.zs", "D:/g/mods/~Link colors/romfs/Tex/Mt_Vest_Player_Adult_Alb.bntx.zs", 12, 0);
    put("mals/usen.sarc.zs", "D:/g/mods/01-Playable Linkle/romfs/Mals/USen.sarc.zs", 13, 0);
    put("mals/usen.sarc.zs", "D:/g/mods/02-Other/romfs/Mals/USen.sarc.zs", 14, 0);
    if (!strstr(host_of("model/player_adult.player_adult.bfres.zs"), "Linkle")) printf("FAIL: Link colors went over Linkle's model\n"), fails++;
    if (!strstr(host_of("tex/mt_vest_player_adult_alb.bntx.zs"), "~Link colors")) printf("FAIL: a file only Link colors has is gone\n"), fails++;
    if (!strstr(host_of("mals/usen.sarc.zs"), "02-Other")) printf("FAIL: two ordinary mods no longer keep the later one\n"), fails++;
    if (colors_gave_way != 1) printf("FAIL: gave way %%d times, not once\n", colors_gave_way), fails++;
    if (link_colors_path("C:/x/~Link colors2/romfs/a") || link_colors_path("~Link colors/a")) printf("FAIL: the folder check\n"), fails++;
    return fails != 0;
}
"""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cc", default=shutil.which("clang") or shutil.which("gcc") or r"C:\Program Files\LLVM\bin\clang.exe")
    a = ap.parse_args()
    src = (ROOT / "host" / "mods.c").read_text(encoding="utf-8")
    start = src.index("typedef struct { char *key; char *host;")
    m = re.search(r"static void put\(const char \*key.*?\n\}\n", src[start:], re.S)
    if not m:
        print("FAIL: put not found in host/mods.c"); return 1
    cut = src[start:start + m.end()]
    with tempfile.TemporaryDirectory() as tmp:
        c = Path(tmp) / "t.c"
        exe = Path(tmp) / ("t.exe" if os.name == "nt" else "t")
        c.write_text(MAIN % cut, encoding="utf-8")
        r = subprocess.run([a.cc, "-std=gnu11", "-o", str(exe), str(c)], capture_output=True, text=True)
        if r.returncode:
            print("FAIL: build\n" + r.stderr); return 1
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        print(r.stdout.strip() or "PASS")
        return r.returncode


if __name__ == "__main__":
    sys.exit(main())
