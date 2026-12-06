"""(Triforce, 12-05) The HDR row offers Native + RenoDX only on a display that lists an HDR10 surface.

A player picked Native + RenoDX on a display without HDR10 and, after the restart it asks for, had RenoDX's HDR picture with no
HDR output to show it. create_swapchain now notes whether the display lists any HDR10 surface (dev.hdr10_listed), whatever the
HDR row says, and the menu's merged_step steps the HDR row over Off, Expanded and Native alone there (hdr_renodx_offered).

Source checks:
- vk_internal.h: Device::hdr10_listed, true until the first swapchain is made (the row offers everything before that);
- vk_main.cpp create_swapchain: hdr10_listed set from the surface's formats BEFORE `if (opts.hdr)`, so it is known with HDR off;
- vk_menu.cpp: hdr_renodx_offered() is renodx_built() && dev.hdr10_listed, and merged_step's HDR range takes it.

    python -I -B tests/test_hdr_renodx_offer.py
"""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
fails = []


def check(ok, why):
    if not ok:
        fails.append(why)


internal = (ROOT / "gpu/vk/vk_internal.h").read_text(encoding="utf-8")
main = (ROOT / "gpu/vk/vk_main.cpp").read_text(encoding="utf-8")
menu = (ROOT / "gpu/vk/vk_menu.cpp").read_text(encoding="utf-8")

check("    bool hdr10_listed = true;" in internal, "Device::hdr10_listed is not there, or not true until a swapchain is made")

at = main.find("    dev.hdr10_listed = false;")
loop = main.find("        if (f.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT) dev.hdr10_listed = true;")
gate = main.find("    if (opts.hdr) {", at if at >= 0 else 0)
check(at >= 0 and loop > at, "create_swapchain does not note whether the display lists an HDR10 surface")
check(at >= 0 and gate > loop, "hdr10_listed is noted inside the HDR row's branch: with HDR off it would never be known")

check("bool hdr_renodx_offered() { return renodx_built() && dev.hdr10_listed; }" in menu,
      "hdr_renodx_offered is not RenoDX's shaders and an HDR10 display")
step = menu[menu.find("int merged_step(const int* value, int v, int dir) {"):]
step = step[:step.find("\n}\n")]
check("value == &merged.hdr ? (hdr_renodx_offered() ? 3 : 2)" in step,
      "merged_step's HDR range does not leave out Native + RenoDX where it cannot show")
check("renodx_built() ? 3 : 2" not in step, "merged_step still offers Native + RenoDX on a display without HDR10")

if fails:
    for f in fails:
        print("FAIL:", f)
    sys.exit(1)
print("PASS: the HDR row offers Native + RenoDX only on a display that lists an HDR10 surface; Off, Expanded and Native stay")
