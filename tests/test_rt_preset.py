"""(Triforce) The Graphics tab's Ray tracing row (gpu/vk/rt_preset.h, opts.rt_preset) over the Ray tracing settings page's rows
(opts.rt_*): its presets built as C++ and run (a preset sets its rows; a row moved by hand makes the row the preset the rows
match, else Custom, which the arrows never land on; the levels go from cheap to dear), and the Insert menu's wiring read from the
source: every part off by default, the rows' keys in triforce_options.ini, set_row's step and rt_row_set, the preset taken again
after the options file is read, and every row's help marked [EXPERIMENTAL]. No game, GPU or Vulkan.

python -I -B tests/test_rt_preset.py [--cxx g++]
"""
import argparse
import re
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"

PROGRAM = r"""
#include "rt_preset.h"
#include <cstdio>
#include <cstring>
#include <initializer_list>
using namespace mkwvk::rt_preset;
#define CHECK(name, c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s\n", name); return 1; } } while (0)
static bool same(const int* a, std::initializer_list<int> b) {
    int i = 0;
    for (int x : b) if (a[i++] != x) return false;
    return true;
}
// (as the menu does it: a preset chosen puts its values in, then the row is the preset the rows match)
static int choose(int p, int v[kRows]) { apply(p, v); return preset_of(v); }
int main() {
    CHECK("the defaults are Off", preset_of(kDefaults) == OFF);
    int v[kRows];
    std::memcpy(v, kDefaults, sizeof v);
    CHECK("High", choose(HIGH, v) == HIGH && same(v, {3, 1, 1, 1, 1, 1, 1}));
    v[AO] = 4;
    CHECK("the AO at Ultra: no preset's", preset_of(v) == CUSTOM);
    CHECK("Off turns every part off, the roughness kept", choose(OFF, v) == OFF && same(v, {0, 0, 0, 0, 0, 0, 1}));
    v[AO] = 1, v[SUN] = 1;
    CHECK("the rows at Low's values: Low", preset_of(v) == LOW);
    CHECK("Medium", choose(MEDIUM, v) == MEDIUM && same(v, {2, 1, 0, 1, 0, 1, 0}));
    v[ROUGH] = 3;
    CHECK("Medium with another roughness: Custom", preset_of(v) == CUSTOM);
    // (Custom is shown, never landed on: the arrows step over the presets alone)
    CHECK("right from Custom", step(CUSTOM, 1) == OFF);
    CHECK("left from Custom", step(CUSTOM, -1) == HIGH);
    CHECK("right from High", step(HIGH, 1) == OFF);
    CHECK("left from Off", step(OFF, -1) == HIGH);
    CHECK("right from Low", step(LOW, 1) == MEDIUM);
    CHECK("a preset past the presets changes nothing", (apply(CUSTOM, v), same(v, {2, 1, 0, 1, 0, 1, 3})));
    // (each level has every part the one before has, at the same step or a higher one)
    for (int p = 1; p < kPresets; p++)
        for (int i = 0; i < ROUGH; i++)
            CHECK("the levels go from cheap to dear", kSets[p][i] >= kSets[p - 1][i]);
    // (each preset's values are the rows' own: the AO's 0 to 4, a toggle's 0 or 1, the roughness's 0 to 3 or left)
    for (int p = 0; p < kPresets; p++)
        for (int i = 0; i < kRows; i++) {
            const int top = i == AO ? 4 : i == ROUGH ? 3 : 1;
            CHECK("a preset's value in its row's range", kSets[p][i] >= (i == ROUGH ? -1 : 0) && kSets[p][i] <= top);
        }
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
        r = subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-I", str(VK), str(src), "-o", str(exe)],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        need(not r.returncode, "the program did not build:\n" + r.stdout)
        r = subprocess.run([str(exe)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        need(not r.returncode and "ok" in r.stdout.split(), "the presets failed:\n" + r.stderr + r.stdout)

    header = (VK / "vk_menu.h").read_text(encoding="utf-8")
    need("int rt_preset = 0;" in header and "int rt_ao = 0, rt_sun = 0, rt_lamps = 0, rt_gi = 0, rt_lanterns = 0, rt_refl = 0;" in header,
         "vk_menu.h: the Ray tracing rows are not all off by default")
    need("int rt_refl_rough = 1;" in header, "vk_menu.h: the reflections' max roughness is not Medium by default")
    menu = (VK / "vk_menu.cpp").read_text(encoding="utf-8")
    keys = {"Ray tracing": "ray_tracing_preset", "Ray-traced ambient occlusion": "rt_ambient_occlusion",
            "Ray-traced sun shadows": "rt_sun_shadows", "Ray-traced lamp shadows": "rt_lamp_shadows",
            "Ray-traced global illumination": "rt_global_illumination", "Ray-traced lantern lights": "rt_lantern_lights",
            "Ray-traced reflections": "rt_reflections", "Reflections: max roughness": "rt_reflections_roughness"}
    for name, key in keys.items():
        need('{"%s", "%s"}' % (name, key) in menu, "vk_menu.cpp ini_key: %s is not saved as %s" % (name, key))
    need("if (r.value == &opts.rt_preset) v = rt_preset::step(*r.value, dir);" in menu, "vk_menu.cpp set_row: the preset's arrows")
    need("    rt_row_set(r.value);" in menu, "vk_menu.cpp set_row: a row's change is not told to rt_row_set")
    need("        fclose(f);\n        rt_row_set(nullptr);" in menu, "vk_menu.cpp: the preset is not taken again after the file is read")
    need('{TAB_RT, TAB_GRAPHICS, kRtRow, "Ray tracing"},' in menu, "vk_menu.cpp kSubPages: no Ray tracing settings page")
    # (every row of the preset and its page: help marked [EXPERIMENTAL], no restart)
    rows = re.findall(r'\{(TAB_GRAPHICS|TAB_RT), (?:"([^"]+)"|kRtRow), ([^,]+), [^"]*?"(\[EXPERIMENTAL\][^"]*)"', menu)
    rows = [r for r in rows if not r[1].startswith("DLSS 5")]   # (the Graphics tab's DLSS 5 rows are experimental too: not these)
    need(len(rows) == 9, "vk_menu.cpp: the Ray tracing rows, their page's row and their help: %d found, 9 wanted" % len(rows))
    print("ok: test_rt_preset")


if __name__ == "__main__":
    main()
