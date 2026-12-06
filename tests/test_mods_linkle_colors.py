"""((Triforce, 12-05) host/mods.c: the launcher's Character tab writes Linkle's colours into "~Linkle colors", a folder of their own
(launcher/Logic/Character/LinkColors.cs), because "~Link colors" gives way to any other mod's file (12-04, test_mods_link_colors.py)
and her dyed files carry her mod's own names. This checks, with the loader's own code cut from host/mods.c (Mod, mod_cmp: the
order mods load in; Entry, link_colors_path, put: who wins a file two mods carry), that:
- "~Linkle colors" sorts after her mod, numbered or not, and after "~Link colors"; it is an ordinary mod: its files win over hers;
- "~Link colors" still gives way to her files;
- the folder-name rule that leaves "-..." and "_..." folders out (find_mods) is still in host/mods.c (the launcher switches her
  colours off as "_~Linkle colors" when her mod is off).
--mods <folder>: the same with a real mods folder (walked as find_mods walks it: a mod is a folder holding romfs, exefs or cheats,
at most 4 deep, "-", "_" and "." folders left out): the loader's order, and the winner of every file two mods carry.
python tests/test_mods_linkle_colors.py [--cc <compiler>] [--mods <folder>]"""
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
#include <strings.h>
#define _strdup strdup
#define _stricmp strcasecmp
#endif
#define MAX_PATH 260
%s
%s
/* input: "M <name>" then that mod's "F <key>\t<host>" lines */
static char *file_mod[200000], *file_key[200000], *file_host[200000];
static int nfiles;
int main(int argc, char **argv) {
    FILE *in = fopen(argv[1], "rb");
    if (!in) return 2;
    static Mod mods[512];
    int nmods = 0;
    char line[4096];
    while (fgets(line, sizeof line, in)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] == 'M') { snprintf(mods[nmods].name, MAX_PATH, "%%s", line + 2); snprintf(mods[nmods].path, MAX_PATH, "%%s", line + 2); nmods++; }
        else if (line[0] == 'F' && nmods) {
            char *tab = strchr(line + 2, '\t');
            if (!tab) continue;
            *tab = 0;
            file_mod[nfiles] = _strdup(mods[nmods - 1].name); file_key[nfiles] = _strdup(line + 2); file_host[nfiles] = _strdup(tab + 1); nfiles++;
        }
    }
    fclose(in);
    qsort(mods, (size_t)nmods, sizeof *mods, mod_cmp);
    for (int i = 0; i < nmods; i++) {
        printf("ORDER %%d %%s\n", i + 1, mods[i].name);
        for (int k = 0; k < nfiles; k++) if (!strcmp(file_mod[k], mods[i].name)) put(file_key[k], file_host[k], 1, 0);
    }
    for (int k = 0; k < nfiles; k++) {
        int n = 0;
        for (int j = 0; j < nfiles; j++) n += !strcmp(file_key[j], file_key[k]);
        int first = 1;
        for (int j = 0; j < k; j++) if (!strcmp(file_key[j], file_key[k])) first = 0;
        if (n > 1 && first) {
            for (size_t i = 0; i < table_cap; i++) if (table[i].key && !strcmp(table[i].key, file_key[k])) printf("WIN %%s\t%%s\n", file_key[k], table[i].host);
        }
    }
    printf("GAVE %%d\n", colors_gave_way);
    return 0;
}
"""


def cut(src):
    start = src.index("typedef struct { char *key; char *host;")
    m = re.search(r"static void put\(const char \*key.*?\n\}\n", src[start:], re.S)
    mod_t = re.search(r"typedef struct \{ char path\[MAX_PATH\]; char name\[MAX_PATH\]; \} Mod;", src)
    cmp_ = re.search(r"static int mod_cmp\(const void \*a, const void \*b\) \{[^\n]*\}\n", src)
    if not (m and mod_t and cmp_):
        return None
    return mod_t.group(0) + "\n" + cmp_.group(0), src[start:start + m.end()]


def walk(mods):
    """The mods of a mods folder as host/mods.c find_mods finds them: (name, [(key, host)])."""
    out = []
    def go(d, name, depth):
        if depth > 0 and any(os.path.exists(os.path.join(d, p)) for p in ("romfs", "exefs", "cheats")):
            files = []
            rr = os.path.join(d, "romfs")
            for base, _, fs in os.walk(rr):
                for f in fs:
                    host = os.path.join(base, f)
                    files.append((os.path.relpath(host, rr).replace("\\", "/").lower(), host.replace("\\", "/")))
            out.append((name, files))
            return
        if depth >= 4:
            return
        for e in sorted(os.listdir(d)):
            p = os.path.join(d, e)
            if not os.path.isdir(p) or e[0] in "._-":
                continue
            go(p, (name + "/" if name else "") + e, depth + 1)
    go(mods, "", 0)
    return out


def run(cc, src, mods, tmp):
    parts = cut(src)
    if not parts:
        print("FAIL: Mod, mod_cmp or put not found in host/mods.c"); return None
    c = Path(tmp) / "t.c"
    exe = Path(tmp) / ("t.exe" if os.name == "nt" else "t")
    c.write_text(MAIN % parts, encoding="utf-8")
    r = subprocess.run([cc, "-std=gnu11", "-o", str(exe), str(c)], capture_output=True, text=True)
    if r.returncode:
        print("FAIL: build\n" + r.stderr); return None
    inp = Path(tmp) / "in.txt"
    with open(inp, "w", encoding="utf-8", newline="\n") as f:
        for name, files in mods:
            f.write("M " + name + "\n")
            for k, h in files:
                f.write("F " + k + "\t" + h + "\n")
    r = subprocess.run([str(exe), str(inp)], capture_output=True, text=True)
    return r.stdout


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cc", default=shutil.which("clang") or shutil.which("gcc") or r"C:\Program Files\LLVM\bin\clang.exe")
    ap.add_argument("--mods")
    a = ap.parse_args()
    src = (ROOT / "host" / "mods.c").read_text(encoding="utf-8")
    fails = 0
    # (find_mods still leaves out "-", "_" and "." folders: the launcher's switches rely on it)
    if not re.search(r"fd\.cFileName\[0\] == '-' \|\| fd\.cFileName\[0\] == '_'", src) or "fd.cFileName[0] == '.'" not in src:
        print("FAIL: find_mods' rule for folders that are off is not where it was"); fails += 1
    with tempfile.TemporaryDirectory() as tmp:
        if a.mods:
            out = run(a.cc, src, walk(a.mods), tmp)
            if out is None: return 1
            print(out.strip())
            return 0
        her, mine, link = "01-Playable Linkle - Total Conversion", "~Linkle colors", "~Link colors"
        iris, dress = "tex/mt_eyeiris_linkle_adult_alb.bntx.zs", "model/npc_kokiri_wc_002.player_linkle_child.bfres.zs"
        mods = [
            (mine, [(iris, "D:/g/mods/" + mine + "/romfs/Tex/Mt_EyeIris_Linkle_Adult_Alb.bntx.zs"), (dress, "D:/g/mods/" + mine + "/romfs/Model/x")]),
            (her, [(iris, "D:/g/mods/" + her + "/romfs/Tex/Mt_EyeIris_Linkle_Adult_Alb.bntx.zs"), (dress, "D:/g/mods/" + her + "/romfs/Model/x"),
                   ("tex/mt_vest_player_adult_alb.bntx.zs", "D:/g/mods/" + her + "/romfs/Tex/Mt_Vest_Player_Adult_Alb.bntx.zs")]),
            (link, [("tex/mt_vest_player_adult_alb.bntx.zs", "D:/g/mods/" + link + "/romfs/Tex/Mt_Vest_Player_Adult_Alb.bntx.zs")]),
            ("Playable Linkle", []), ("zz-last letters", []), ("~Randomizer Saturday", []),
        ]
        out = run(a.cc, src, mods, tmp)
        if out is None: return 1
        order = [l.split(" ", 2)[2] for l in out.splitlines() if l.startswith("ORDER ")]
        win = dict(l[4:].split("\t", 1) for l in out.splitlines() if l.startswith("WIN "))
        for other in (her, "Playable Linkle", "zz-last letters", link):
            if order.index(mine) < order.index(other):
                print("FAIL: " + mine + " loads before " + other + ": " + ", ".join(order)); fails += 1
        if mine not in win.get(iris, ""): print("FAIL: her dyed iris did not win: " + win.get(iris, "?")); fails += 1
        if mine not in win.get(dress, ""): print("FAIL: her colours' young model did not win: " + win.get(dress, "?")); fails += 1
        if her not in win.get("tex/mt_vest_player_adult_alb.bntx.zs", ""): print("FAIL: ~Link colors no longer gives way to her file"); fails += 1
        if "GAVE 1" not in out: print("FAIL: " + out.strip().splitlines()[-1] + ", not 1 (only ~Link colors gives way)"); fails += 1
    print("PASS" if not fails else "")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
