"""The D-pad's items and the R Stick Mode's C buttons where the game draws its HUD, whatever the window's shape, the HUD
position and N64 Classic's TV (gpu/vk/vk_menu.cpp hud_map, draw_radial_dpad, draw_c_buttons; host/oot_shield_button.c
hos_oot_agony_place; no game).

(Triforce) The owner's "fix the Navi icon so it aligns properly with different screen resolutions": the C buttons' up is the
game's own Navi, moved there in the HUD's layout (3 of its units to a pixel at 720p), while the C buttons around her and the
D-pad's items were drawn by the window's height from its edges. That holds only for a 16:9 picture filling the window and a
flat screen: on a 16:10 window, a picture letterboxed or pillarboxed, a picture narrower than 16:9 (the layouts squeezed
across), the HUD position's Screen edges (the HUD's sides moved out) and under N64 Classic's TV (its curve bends the game's
HUD, Navi a little in and down from the C buttons' up, as in the owner's video) the two parted. Now everything drawn beside the
HUD goes through the game's own grid (game_grid.h canvas_point) and the TV's curve (n64_rules.h shown_at, the inverse of the
mouse's screen_point). This compiles game_grid.h and n64_rules.h alone and checks:

- a 16:9 picture filling the window, at 1280 x 720, 1920 x 1080 and 2560 x 1440: every place as before (the C buttons' middle
  96 from the right and 95 down, or 98.5 and 222.5 under the ZR item; the D-pad's 96, 164; the pause pages' from the middle);
- Navi's place in the layout (the C buttons' up) and the C buttons' drawn up together on a 16:10 window (bars above and
  below), a 16:10 picture (squeezed across), a 21:9 picture in its window and letterboxed, a 4:3 picture pillarboxed;
- Screen edges: the ZR item's side out as far as the D-pad's side, the C buttons with it;
- the TV: shown_at undoes screen_point at every curve and squash, and a point drawn there is the one the TV shows the
  picture's at; at the Slight curve Navi's place at 1280 x 720 moves in and down by what the owner's video shows;
and reads the sources: the drawing takes its places from hud_map, the host moves Navi by the sides' moves and tells the
renderer.

    python -I -B tests/test_hud_overlay_place.py [--cxx clang++]
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"
RUN_ALL_ARGS = ["--cxx", "{cxx}"]


def check(ok, why):
    if not ok:
        raise SystemExit("FAIL: " + why)


def block(text, head):
    start = text.index(head)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


PROGRAM = r"""
#include <cmath>
#include <cstdio>
#include <cstdint>
#include "game_grid.h"
#include "n64_rules.h"
using namespace mkwvk;
namespace nr = mkwvk::n64_rules;
static int fails = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL:%d %s\n", __LINE__, #x); fails++; } } while (0)
static bool near(float a, float b, float tol = 0.01f) { return std::fabs(a - b) <= tol; }
// (vk_menu.cpp HudMap::at: a point of the 1280 x 720 HUD, from its top left, moved by mx of the canvas's units)
static game_grid::Point hud(const game_grid::Place& g, float x, float y, float mx = 0) {
    return game_grid::canvas_point(g, (x - 640.0f) * 3.0f + mx, (360.0f - y) * 3.0f);
}
int main() {
    // ---- a 16:9 picture filling the window: as the window's height from its edges placed them before ----
    const uint32_t sizes[3][2] = {{1280, 720}, {1920, 1080}, {2560, 1440}};
    for (const auto& s : sizes) {
        const float w = (float)s[0], h = (float)s[1], u = h / 720.0f;
        const game_grid::Place g = game_grid::of(s[0], s[1], s[0], s[1], 0);
        game_grid::Point p = hud(g, 1280 - 96.0f, 95.0f);
        CHECK(near(p.x, w - 96 * u) && near(p.y, 95 * u));   // (the C buttons' middle, the Shield button ZR)
        p = hud(g, 1280 - 98.5f, 222.5f);
        CHECK(near(p.x, w - 98.5f * u) && near(p.y, 222.5f * u));   // (under the ZR item)
        p = hud(g, 96.0f, 164.0f);
        CHECK(near(p.x, 96 * u) && near(p.y, 164 * u));   // (the D-pad's middle)
        p = hud(g, 640 - 522.5f, 173.5f);
        CHECK(near(p.x, w * 0.5f - 522.5f * u) && near(p.y, 173.5f * u));   // (a pause page's, from the middle)
        p = hud(g, 1280 - 96.0f + 40.0f, 95.0f);
        CHECK(near(p.x, w - 96 * u + 40 * u));   // (C-right, 40 from the middle)
    }
    // ---- Navi's place in the layout and the C buttons' up drawn, together on other shapes ----
    // (Navi is moved to the C buttons' up in the layout's units: (1184, 55) at 720p with the Shield button ZR. The game draws
    // her through its grid: the C buttons' up is now drawn through the same one)
    const struct { uint32_t pw, ph, ww, wh; double r; } shapes[] = {
        {2560, 1440, 1920, 1200, 0},          // (16:10 window, 16:9 picture: bars above and below)
        {2304, 1440, 1920, 1200, 16.0 / 10},  // (16:10 picture: the whole window, squeezed across)
        {3416, 1440, 2560, 1080, 64.0 / 27},  // (21:9 picture in its window: the HUD in the middle 16:9)
        {3416, 1440, 1600, 900, 64.0 / 27},   // (21:9 picture letterboxed in a 16:9 window)
        {1920, 1440, 1920, 1080, 4.0 / 3},    // (4:3 picture pillarboxed, N64 Classic's TV shape)
    };
    for (const auto& k : shapes) {
        const game_grid::Place g = game_grid::of(k.pw, k.ph, k.ww, k.wh, k.r);
        // (where the game draws a point of its canvas: the grid's rectangle is the canvas's)
        const float navi_x = g.x + (1920.0f + 1632.0f) / 3840.0f * g.w, navi_y = g.y + (1080.0f - 915.0f) / 2160.0f * g.h;
        const game_grid::Point up = hud(g, 1184.0f, 55.0f);
        CHECK(near(up.x, navi_x, 0.05f) && near(up.y, navi_y, 0.05f));
        // (and it is inside the picture, on its right, under its top)
        CHECK(up.x > g.pic_x + g.pic_w * 0.5f && up.x < g.pic_x + g.pic_w && up.y > g.pic_y && up.y < g.pic_y + g.pic_h * 0.2f);
        // (the window's height from its edges, as before, was elsewhere on all of these)
        const float u_old = (float)k.wh / 720.0f;
        CHECK(std::fabs(((float)k.ww - 96 * u_old) - up.x) + std::fabs(55 * u_old - up.y) > 3.0f);
    }
    // ---- Screen edges: the HUD's sides moved out (host/hos_wide_ui.c, told by host/oot_shield_button.c) ----
    {
        const game_grid::Place g = game_grid::of(3416, 1440, 2560, 1080, 64.0 / 27);   // (21:9: the extra half width 640 units)
        const float out = 1920.0f * ((64.0f / 27.0f) / (16.0f / 9.0f) - 1.0f);
        const game_grid::Point dpad = hud(g, 96.0f, 164.0f, -out), up = hud(g, 1184.0f, 55.0f, out);
        CHECK(near(dpad.x, 96.0f * 1.5f) && near(up.x, 2560.0f - 96.0f * 1.5f));   // (each as far from the screen's edge as at 16:9)
    }
    // ---- the TV: shown_at undoes the mouse's screen_point ----
    bool undone = true, inward = true;
    const float px0 = 240.0f, py0 = 0.0f, pw = 1440.0f, ph = 1080.0f;   // (a 4:3 picture in a 16:9 window)
    for (float curve : {0.0f, 0.015f, 0.03f, 0.05f})
        for (float ax : {1.0f, 0.5f})
            for (int gy = 0; gy <= 1080; gy += 27)
                for (int gx = 0; gx <= 1440; gx += 31) {
                    const float x = px0 + (float)gx, y = py0 + (float)gy;
                    const nr::ScreenPoint s = nr::shown_at(x, y, px0, py0, pw, ph, curve, ax, 1.0f);
                    const nr::ScreenPoint back = nr::screen_point(s.x, s.y, px0, py0, pw, ph, curve, ax, 1.0f);
                    undone &= near(back.x, x, 0.02f) && near(back.y, y, 0.02f);
                    // (on a curved screen the picture's points are shown nearer its middle)
                    if (curve > 0.0f && ax == 1.0f) inward &= std::fabs(s.x - 960.0f) <= std::fabs(x - 960.0f) + 1e-3f &&
                                                             std::fabs(s.y - 540.0f) <= std::fabs(y - 540.0f) + 1e-3f;
                }
    CHECK(undone);
    CHECK(inward);
    const nr::ScreenPoint beside = nr::shown_at(100.0f, 500.0f, px0, py0, pw, ph, 0.03f, 1.0f, 1.0f);
    const nr::ScreenPoint none = nr::shown_at(700.0f, 300.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.03f, 1.0f, 1.0f);
    CHECK(beside.x == 100.0f && beside.y == 500.0f && none.x == 700.0f && none.y == 300.0f);
    // (the owner's video, 1280 x 720 at the Slight curve: Navi drawn about 12 in and 6 down from the C buttons' up)
    const nr::ScreenPoint navi = nr::shown_at(1184.0f, 55.0f, 0.0f, 0.0f, 1280.0f, 720.0f, 0.015f, 1.0f, 1.0f);
    CHECK(navi.x < 1184.0f - 8.0f && navi.x > 1184.0f - 16.0f && navi.y > 55.0f + 3.0f && navi.y < 55.0f + 10.0f);
    if (!fails) std::puts("the D-pad's items and the C buttons on the game's HUD");
    return fails ? 1 : 0;
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="clang++")
    args = parser.parse_args()
    menu = (VK / "vk_menu.cpp").read_text(encoding="utf-8")
    hm = block(menu, "struct HudMap {")
    check("game_grid::canvas_point(g, ux, uy)" in hm and "if (tv) n64_screen_shown(&x, &y, w, h);" in hm,
          "hud_map does not place through the game's grid and the TV's curve")
    mk = block(menu, "HudMap hud_map(const ui::Ctx& c) {")
    check("m.g = menu_grid(c.w, c.h)" in mk and "m.tv = !vk_xr_head_active();" in mk,
          "hud_map is not the last present's grid, or bends a headset's HUD panel too")
    dp = block(menu, "void draw_radial_dpad(ui::Ctx& c, bool glyph, int page = 0) {")
    cb = block(menu, "void draw_c_buttons(ui::Ctx& c, int page = 0) {")
    at = block(menu, "void draw_radial_dpad_at(ui::Ctx& c, const HudMap& m,")
    for name, body in (("draw_radial_dpad", dp), ("draw_c_buttons", cb)):
        check("const HudMap m = hud_map(c);" in body and "if (!page) radial_menu_hud_moves_now(moved);" in body,
              name + " is not placed by hud_map with the HUD's sides' moves")
        check("c.w - " not in body and "c.h / 720" not in body, name + " still takes the window's edges and height")
    cba = block(menu, "void draw_c_buttons_at(ui::Ctx& c, const HudMap& m, float x, float y, float mx, float my) {")
    check("draw_c_buttons_at(c, m, x, y, moved[2], moved[3]);" in cb and "m.at(x + dx[d] * 40, y + dy[d] * 40, mx, my)" in cba,
          "the C buttons do not move with the ZR item's side")
    check("draw_radial_dpad_at(c, m, x, y, moved[0], moved[1], glyph);" in dp, "the D-pad's items do not move with the D-pad's side")
    check("m.at(x + dx[d] * 40, y + dy[d] * 40, mx, my)" in at and "m.canvas(fly_x, fly_y)" in at and "c.w * 0.5f" not in at,
          "the D-pad's items or a put's flight are not placed by hud_map")
    host = (ROOT / "host" / "oot_shield_button.c").read_text(encoding="utf-8")
    ap = block(host, "void hos_oot_agony_place(Ctx *c) {")
    check("float side[4] = {0.0f, 0.0f, hos_wide_ui_side(), 0.0f};" in ap and "hos_wide_ui_moved(g_cross, &side[0], &side[1]);" in ap and
          "dx += side[2] - nx, dy += side[3] - ny;" in ap and "w->hud_moves(side[0], side[1], side[2], side[3]);" in ap,
          "Navi at the C buttons' up does not take the HUD's sides' moves, or the renderer is not told them")
    wide = (ROOT / "host" / "hos_wide_ui.c").read_text(encoding="utf-8")
    check("float hos_wide_ui_side(void) { return __atomic_load_n(&ui_ever, __ATOMIC_ACQUIRE) && ui_on ? ui_ex : 0.0f; }" in wide and
          "*dx = x, *dy = y;" in block(wide, "int hos_wide_ui_moved(uint64_t pane, float *dx, float *dy) {"),
          "host/hos_wide_ui.c does not tell the plan's side move and a pane's move")
    api = (VK / "vk_api.h").read_text(encoding="utf-8")
    table = block(api, "typedef struct MkwVkRadialMenu {")
    check(table.rstrip("}").rstrip().endswith("void (*hud_moves)(float dx, float dy, float rx, float ry);"),
          "vk_api.h: MkwVkRadialMenu does not end with hud_moves")
    rm = (VK / "radial_menu.cpp").read_text(encoding="utf-8")
    check("radial_menu_save_slot, radial_menu_hud_moves\n" in rm, "radial_menu_table does not give hud_moves last")
    with tempfile.TemporaryDirectory(prefix="hud-place-") as tmp:
        src, exe = Path(tmp) / "place.cpp", Path(tmp) / "place.exe"
        src.write_text(PROGRAM, encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-I" + str(VK), str(src), "-o", str(exe)], check=True)
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        check(r.returncode == 0, "the places:\n" + r.stdout)
        print(r.stdout.strip())
    print("PASS: the D-pad's items and the C buttons where the game draws its HUD, in every window shape and under the TV")


if __name__ == "__main__":
    main()
