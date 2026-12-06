"""((Triforce, 12-04) host/hos_main.c steam_shader_cache_path: a driver cache variable that names Steam's shader pre-caching
folder (a non-Steam shortcut's steamapps/shadercache/<id>/...) is recognised in either slash and any case, and nothing else is.
Cuts the function from the source and builds it with a C compiler: python tests/test_steam_shader_cache.py [--cc <compiler>]"""
import argparse, os, re, shutil, subprocess, sys, tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

MAIN = r"""
#include <stdio.h>
#include <string.h>
%s
int main(void) {
    struct { const char *path; int steam; } cases[] = {
        {"C:|Steam|steamapps|shadercache|3160448451|nvidiav1", 1},
        {"D:|Games|SteamLibrary|SteamApps|ShaderCache|123|nvidiav1", 1},
        {"/home/deck/.local/share/Steam/steamapps/shadercache/3160448451/mesa_shader_cache", 1},
        {"G:|Games|triforce|triforce_nvidia_cache", 0},
        {"/home/me/.cache/nvidia", 0},
        {"C:|steamapps|shadercacheX", 0},
        {"", 0},
    };
    int fails = 0;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {   /* (| stands for a backslash: Windows paths) */
        static char buf[512];
        snprintf(buf, sizeof buf, "%%s", cases[i].path);
        for (char *p = buf; *p; p++) if (*p == '|') *p = 92;
        cases[i].path = buf;
        if (steam_shader_cache_path(cases[i].path) != cases[i].steam) printf("FAIL %%s\n", cases[i].path), fails++;
    }
    if (steam_shader_cache_path(NULL)) printf("FAIL NULL\n"), fails++;
    return fails != 0;
}
"""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cc", default=shutil.which("clang") or shutil.which("gcc") or r"C:\Program Files\LLVM\bin\clang.exe")
    a = ap.parse_args()
    src = (ROOT / "host" / "hos_main.c").read_text(encoding="utf-8")
    m = re.search(r"static int steam_shader_cache_path\(const char \*v\) \{.*?\n\}\n", src, re.S)
    if not m:
        print("FAIL: steam_shader_cache_path not found in host/hos_main.c")
        return 1
    with tempfile.TemporaryDirectory() as tmp:
        c = Path(tmp) / "t.c"
        exe = Path(tmp) / ("t.exe" if os.name == "nt" else "t")
        c.write_text(MAIN % m.group(0), encoding="utf-8")
        r = subprocess.run([a.cc, "-std=c11", "-Wall", "-o", str(exe), str(c)], capture_output=True, text=True)
        if r.returncode:
            print("FAIL: build\n" + r.stderr)
            return 1
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        print(r.stdout.strip() or "PASS")
        return r.returncode


if __name__ == "__main__":
    sys.exit(main())
