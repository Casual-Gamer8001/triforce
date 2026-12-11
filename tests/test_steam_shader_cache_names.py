"""A start from a Steam shortcut uses the same NVIDIA shader cache as one from the launcher (host/hos_main.c
steam_shader_cache_drop, run before the driver loads).

Steam's shader pre-caching points a non-Steam shortcut's driver caches at a folder of its own
(__GL_SHADER_DISK_CACHE_PATH in steamapps/shadercache, dropped since 12-04) and names NVIDIA's cache files after itself
(__GL_SHADER_DISK_CACHE_APP_NAME, _READ_ONLY_APP_NAME, _READ_ONLY_APP_NAME_2 = steamapp_...): with the folder dropped,
the name alone still had NVIDIA's driver make a cold steamapp_shader_cache0.bin beside the warm file, and the shaders
were compiled again. The three functions are cut from the file and run in a process of their own, with the real
environment calls: Steam's names (any case, a read-only list too) and folder are dropped, a player's own name and
folder are left, HOS_KEEP_STEAM_SHADER_CACHE=1 keeps them all, Steam's Fossilize layer is switched off either way.

    python -I -B tests/test_steam_shader_cache_names.py [--cc clang]   (tests/test_steam_shader_cache.py: the folder's own rule)
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

RUN_ALL_ARGS = ["--cc", "clang"]
ROOT = Path(__file__).resolve().parents[1]
NAMES = ("__GL_SHADER_DISK_CACHE_APP_NAME", "__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME",
         "__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME_2", "__GL_SHADER_DISK_CACHE_PATH",
         "ENABLE_VK_LAYER_VALVE_steam_fossilize_1", "DISABLE_VK_LAYER_VALVE_steam_fossilize_1")


def fail(message):
    raise SystemExit("FAIL: " + message)


def block(source, marker):
    start = source.index(marker)
    end = source.index("{", start) + 1
    depth = 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


FIXTURE = r"""
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
static void hos_log(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    printf("log: ");
    vprintf(fmt, a);
    printf("\n");
    va_end(a);
}
@CUT@
int main(void) {
    steam_shader_cache_drop();
    static const char *const names[] = {@NAMES@};
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        const char *v = getenv(names[i]);
        printf("%s=%s\n", names[i], v && *v ? v : "(none)");
    }
    return 0;
}
"""
STEAM = {"__GL_SHADER_DISK_CACHE_APP_NAME": "steamapp_shader_cache0",
         "__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME": "SteamApp_Shader_Cache1;steamapp_shader_cache2",
         "__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME_2": "steamapp_x",
         "__GL_SHADER_DISK_CACHE_PATH": "C:\\Steam\\steamapps\\shadercache\\3160448451\\nvidiav1",
         "ENABLE_VK_LAYER_VALVE_steam_fossilize_1": "1", "SteamAppId": "3160448451"}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="clang")
    args = parser.parse_args()
    cc = shutil.which(args.cc)
    if not cc:
        raise SystemExit("C compiler not found: " + args.cc)
    source = (ROOT / "host" / "hos_main.c").read_text(encoding="utf-8")
    try:
        cut = "\n".join(block(source, m) for m in ("static int steam_shader_cache_path(const char *v) {",
                                                    "static int steam_shader_cache_name(const char *v) {",
                                                    "static void steam_shader_cache_drop(void) {"))
    except ValueError as e:
        fail("a function this test cuts is not in host/hos_main.c (%s)" % e)
    if "steam_shader_cache_drop();" not in source[source.index("int main(int argc, char **argv) {"):]:
        fail("main does not call steam_shader_cache_drop")
    fixture = FIXTURE.replace("@CUT@", cut).replace("@NAMES@", ", ".join('"%s"' % n for n in NAMES))
    base = {k: v for k, v in os.environ.items() if not (k.startswith("__GL_") or k.startswith("HOS_") or "fossilize" in k.lower()
                                                         or k in ("SteamAppId", "SteamGameId"))}
    flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    with tempfile.TemporaryDirectory(prefix="steam-shader-cache-") as tmp:
        folder = Path(tmp)
        (folder / "fixture.c").write_text(fixture, encoding="utf-8")
        exe = folder / ("fixture.exe" if os.name == "nt" else "fixture")
        built = subprocess.run([cc, "-std=gnu11", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                                str(folder / "fixture.c"), "-o", str(exe)], capture_output=True, text=True)
        if built.returncode:
            print(built.stdout + built.stderr)
            fail("the fixture did not build")

        def run(extra):
            r = subprocess.run([str(exe)], env=dict(base, **extra), capture_output=True, text=True, timeout=60,
                               creationflags=flags)
            if r.returncode:
                fail("the fixture stopped: " + r.stdout + r.stderr)
            got = dict(line.split("=", 1) for line in r.stdout.splitlines() if "=" in line and not line.startswith("log:"))
            return got, [line for line in r.stdout.splitlines() if line.startswith("log:")]

        got, logs = run(STEAM)
        for name in NAMES[:4]:
            if got[name] != "(none)":
                fail("Steam's %s is kept: %s" % (name, got[name]))
        if got["ENABLE_VK_LAYER_VALVE_steam_fossilize_1"] != "(none)" or got["DISABLE_VK_LAYER_VALVE_steam_fossilize_1"] != "1":
            fail("Steam's Fossilize layer is not switched off")
        if sum("shader pre-caching name: dropped" in line for line in logs) != 3:
            fail("each dropped name is not said once:\n" + "\n".join(logs))
        own = {"__GL_SHADER_DISK_CACHE_APP_NAME": "mygame", "__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME": "steam",
               "__GL_SHADER_DISK_CACHE_PATH": "D:\\caches\\nv"}
        got, logs = run(own)
        for name, value in own.items():
            if got[name] != value:
                fail("the player's own %s is not kept: %s" % (name, got[name]))
        got, logs = run(dict(STEAM, HOS_KEEP_STEAM_SHADER_CACHE="1"))
        for name in NAMES[:4]:
            if got[name] != STEAM[name]:
                fail("HOS_KEEP_STEAM_SHADER_CACHE=1 does not keep %s: %s" % (name, got[name]))
        if got["ENABLE_VK_LAYER_VALVE_steam_fossilize_1"] != "(none)":
            fail("HOS_KEEP_STEAM_SHADER_CACHE=1 keeps the Fossilize layer (its own switch is HOS_KEEP_STEAM_FOSSILIZE)")
    print("PASS: Steam's NVIDIA cache names (any case, a read-only list) and folder are dropped before the driver loads, a "
          "player's own are kept, HOS_KEEP_STEAM_SHADER_CACHE=1 keeps them, Fossilize off either way")


if __name__ == "__main__":
    main()
