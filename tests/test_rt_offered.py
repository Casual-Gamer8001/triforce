"""Whether the Graphics tab offers the Ray tracing rows (gpu/vk/rt_offered.h rt_rows_offered): a device that traces and, from
NVIDIA, an RTX card (others run ray queries in software); the rule built as C++ and run on invented devices, and (Triforce) the
Insert menu's row_shown taking every Ray tracing row by it (gpu/vk/vk_menu.cpp rt_offered_here), and the device's ray tracing
extensions asked only where it holds, unless RX_VK_RT turns a part on (vk_rt_scene.cpp scene_device_extensions). No game, GPU or
Vulkan.

python -I -B tests/test_rt_offered.py [--cxx g++]
"""
import argparse
import re
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]

PROGRAM = r"""
#include "rt_offered.h"
#include <cstdio>
#define CHECK(name, c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s\n", name); return 1; } } while (0)
int main() {
    using mkwvk::rt_rows_offered;
    CHECK("an RTX card", rt_rows_offered(true, 0x10de, "NVIDIA GeForce RTX 3090"));
    CHECK("a GTX 16 card", !rt_rows_offered(true, 0x10de, "NVIDIA GeForce GTX 1660 SUPER"));
    CHECK("a GTX 10 card", !rt_rows_offered(true, 0x10de, "NVIDIA GeForce GTX 1080 Ti"));
    CHECK("a TITAN Xp", !rt_rows_offered(true, 0x10de, "NVIDIA TITAN Xp"));
    CHECK("a TITAN V", !rt_rows_offered(true, 0x10de, "NVIDIA TITAN V"));
    CHECK("a Quadro P card", !rt_rows_offered(true, 0x10de, "Quadro P4000"));
    CHECK("a Turing card with no RT cores", !rt_rows_offered(true, 0x10de, "NVIDIA T1000"));
    CHECK("a Quadro RTX card", rt_rows_offered(true, 0x10de, "Quadro RTX 5000"));
    CHECK("an RTX A card", rt_rows_offered(true, 0x10de, "NVIDIA RTX A4000"));
    CHECK("a TITAN RTX", rt_rows_offered(true, 0x10de, "NVIDIA TITAN RTX"));
    CHECK("an AMD card", rt_rows_offered(true, 0x1002, "AMD Radeon RX 6800 XT (RADV NAVI21)"));
    CHECK("the Steam Deck", rt_rows_offered(true, 0x1002, "AMD Custom GPU 0405 (RADV VANGOGH)"));
    CHECK("an Intel card", rt_rows_offered(true, 0x8086, "Intel(R) Arc(TM) A770 Graphics"));
    CHECK("a device that does not trace", !rt_rows_offered(false, 0x10de, "NVIDIA GeForce RTX 4090"));
    CHECK("no name", rt_rows_offered(true, 0x10de, nullptr));
    std::puts("ok");
    return 0;
}
"""


def need(ok, why):
    if not ok:
        raise SystemExit("FAIL: " + why)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        src, exe = Path(tmp) / "t.cpp", Path(tmp) / "t.exe"
        src.write_text(PROGRAM, encoding="utf-8")
        r = subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "gpu" / "vk"), str(src),
                            "-o", str(exe)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        need(not r.returncode, "the program did not build:\n" + r.stdout)
        r = subprocess.run([str(exe)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        need(not r.returncode and "ok" in r.stdout.split(), "the rule failed:\n" + r.stderr + r.stdout)

    vk = ROOT / "gpu" / "vk"
    menu = (vk / "vk_menu.cpp").read_text(encoding="utf-8")
    need("bool rt_offered_here() {\n"
         "    return rt_rows_offered(rt::scene_supported() || rt::scene_capable_unasked(), dev.props.vendorID, dev.props.deviceName);\n"
         "}" in menu, "vk_menu.cpp: rt_offered_here is not rt_rows_offered of the device (asked, or able and not asked)")
    # ((Triforce, 12-08) the extensions asked only with a row on at the start: the Ray tracing row then takes a restart
    need("|| r.value == &opts.rt_preset); }" in menu, "vk_menu.cpp takes_restart: the Ray tracing row takes no restart")
    need("if (!rt::scene_capable_unasked()) return slot >= 0 ? restart_state.start[slot] : 0;" in menu,
         "vk_menu.cpp restart_value_of: the Ray tracing row asks for a restart on a device asked for ray tracing")
    need("return opts.rt_ao || opts.rt_sun || opts.rt_lamps || opts.rt_gi || opts.rt_lanterns || opts.rt_refl ? 1 : 0;" in menu,
         "vk_menu.cpp restart_value_of: the Ray tracing row's restart does not follow every part's row")
    need("((rows[i].value != &opts.rt_preset && rows[i].tab != TAB_RT) || rt_offered_here()) &&" in menu,
         "vk_menu.cpp row_shown: the Ray tracing rows are shown without rt_offered_here")
    rows = re.findall(r'\{(TAB_GRAPHICS|TAB_RT), "([^"]+)", &opts\.(rt_\w+),', menu)
    need(len(rows) == 8 and rows[0][2] == "rt_preset" and all(r[0] == "TAB_RT" for r in rows[1:]),
         "the Ray tracing rows are not the preset and its seven rows on the page: %r" % rows)
    scene = (vk / "vk_rt_scene.cpp").read_text(encoding="utf-8")
    need('if (!getenv("RX_VK_RT") && !rt_rows_offered(true, dev.props.vendorID, dev.props.deviceName)) {' in scene,
         "vk_rt_scene.cpp: the ray tracing extensions are asked of a GPU that is not offered the rows")
    need('if (!getenv("RX_VK_RT") && !rt_rows_on_in_options()) {\n        capable_unasked = true;' in scene,
         "vk_rt_scene.cpp: the ray tracing extensions are asked with every row off")
    for key in ("rt_ambient_occlusion=", "rt_sun_shadows=", "rt_lamp_shadows=", "rt_global_illumination=", "rt_lantern_lights=",
                "rt_reflections=", "ray_tracing_preset="):
        need('"%s"' % key in scene, "vk_rt_scene.cpp rt_rows_on_in_options: %s is not read" % key)
    for name, key in (("Ray tracing", "ray_tracing_preset"), ("Ray-traced ambient occlusion", "rt_ambient_occlusion"),
                      ("Ray-traced sun shadows", "rt_sun_shadows"), ("Ray-traced lamp shadows", "rt_lamp_shadows"),
                      ("Ray-traced global illumination", "rt_global_illumination"),
                      ("Ray-traced lantern lights", "rt_lantern_lights"), ("Ray-traced reflections", "rt_reflections")):
        need('{"%s", "%s"}' % (name, key) in menu, "vk_menu.cpp: %s is not saved as %s, which the device's start reads" % (name, key))
    print("ok: test_rt_offered")


if __name__ == "__main__":
    main()
