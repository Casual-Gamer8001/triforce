"""The Layout preset's Auto on the Controls page (gpu/vk/vk_menu.cpp; the face buttons themselves: host/nn_hid.c
layout_auto_tick, tests/test_bound_keys.py test_layout_auto; no game).

A new profile's Layout preset is Auto: A, B, X and Y where the first controller's maker has them, A on the right on a
Switch pad and at the bottom on an Xbox, PlayStation, Steam or other PC pad. The row's functions are compiled from
vk_menu.cpp as they are, with a stand-in host holding the four face buttons, and run:
- the row's arrows go Auto, Nintendo, Xbox / PC, Swap Face and round (Custom, shown only, goes on to the first or last);
- Auto stays while the faces are one of its two layouts (a binding elsewhere, a control's reset) and a face button bound
  so that two trade places leaves it for Custom; a fixed preset is the faces' as before;
- the menus' A and B (HOS_OPT_MENU_FACE's base) on Auto are the layout it has put on;
- the host is told the row (HOS_OPT_PAD_LAYOUT) only once menu_init has read the file: -1 before.
The rest is read in the source: menu_init's new-profile rule is binds_load's, Reset to defaults chooses Auto, the
renderer answers the option, and the row's choices and its hint for Auto.

    python -I -B tests/test_layout_auto_menu.py [--cxx g++]
"""
import argparse
import re
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]


def check(ok, why):
    if not ok:
        raise SystemExit("FAIL: " + why)


def function(text, head):
    start = text.index(head)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


FIXTURE = r'''#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
enum { HOS_SW_A, HOS_SW_B, HOS_SW_X, HOS_SW_Y };
enum { HOS_PAD_SOUTH, HOS_PAD_EAST, HOS_PAD_WEST, HOS_PAD_NORTH, HOS_PAD_LTRIGGER = 8 };
enum { HOS_BIND_PAD, HOS_BIND_KEY };
static int face[4];
struct Host {
    int (*binding)(int, int, int);
    void (*bind)(int, int, int, int);
    uint32_t (*pad_raw)();
};
static Host host_now = {[](int set, int button, int slot) { return set == HOS_BIND_PAD && !slot && button < 4 ? face[button] : -1; },
                        [](int, int button, int, int code) { if (button >= 0 && button < 4) face[button] = code; },
                        []() -> uint32_t { return 0; }};
static Host* host = &host_now;
struct Options { int pad_layout = 4, pad_layout_base = 0; } opts;
@CODE@
static void set_faces(int a, int b, int x, int y) { face[0] = a, face[1] = b, face[2] = x, face[3] = y; }
#define NINTENDO HOS_PAD_EAST, HOS_PAD_SOUTH, HOS_PAD_NORTH, HOS_PAD_WEST
#define PC HOS_PAD_SOUTH, HOS_PAD_EAST, HOS_PAD_WEST, HOS_PAD_NORTH
#define SWAP HOS_PAD_SOUTH, HOS_PAD_EAST, HOS_PAD_NORTH, HOS_PAD_WEST
int main() {
    // (the row's order: Auto, Nintendo, Xbox / PC, Swap Face, and round; Custom goes on to the first or the last)
    CHECK(layout_step(kLayoutAuto, 1) == 0 && layout_step(0, 1) == 1 && layout_step(1, 1) == 2 && layout_step(2, 1) == kLayoutAuto);
    CHECK(layout_step(kLayoutAuto, -1) == 2 && layout_step(0, -1) == kLayoutAuto && layout_step(2, -1) == 1);
    CHECK(layout_step(3, 1) == kLayoutAuto && layout_step(3, -1) == 2);
    CHECK(std::string(tx_pad_layout(kLayoutAuto)) == "Auto" && std::string(tx_pad_layout(0)) == "Nintendo");
    // (Auto stays while the faces are one of its two layouts; a trade of two faces leaves it)
    opts.pad_layout = kLayoutAuto;
    set_faces(PC);
    CHECK(detect_pad_layout() == kLayoutAuto && menu_layout_base() == 1);
    set_faces(NINTENDO);
    CHECK(detect_pad_layout() == kLayoutAuto && menu_layout_base() == 0);
    set_faces(HOS_PAD_EAST, HOS_PAD_SOUTH, HOS_PAD_WEST, HOS_PAD_NORTH);   // (X and Y traded on the page)
    CHECK(detect_pad_layout() == 3);
    set_faces(SWAP);
    CHECK(detect_pad_layout() == 2);
    // (a fixed preset: the faces' as before)
    opts.pad_layout = 0;
    set_faces(PC);
    CHECK(detect_pad_layout() == 1);
    set_faces(HOS_PAD_LTRIGGER, HOS_PAD_EAST, HOS_PAD_WEST, HOS_PAD_NORTH);
    CHECK(detect_pad_layout() == 3);
    // (the host has the row once the file is read)
    opts.pad_layout = kLayoutAuto;
    CHECK(menu_pad_layout_option() == -1);
    pad_layout_read.store(true);
    CHECK(menu_pad_layout_option() == kLayoutAuto);
    std::puts("PASS: the Layout preset's Auto: its order on the row, kept while the faces are its own, the menus' A and B, the host told once the file is read");
    return 0;
}
'''


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    a = p.parse_args()
    menu = (ROOT / "gpu" / "vk" / "vk_menu.cpp").read_text(encoding="utf-8")
    hid = (ROOT / "host" / "nn_hid.c").read_text(encoding="utf-8")
    replay = (ROOT / "gpu" / "vk" / "vk_replay.cpp").read_text(encoding="utf-8")
    api = (ROOT / "gpu" / "vk" / "vk_api.h").read_text(encoding="utf-8")
    start = menu.index("constexpr int kLayoutAuto = 4;")
    code = "\n".join((
        "#include <string>",
        menu[start:menu.index("\n", menu.index("std::atomic<bool> pad_layout_read"))],
        "bool can_bind() { return host && host->binding && host->bind && host->pad_raw; }",
        function(menu, "const char* tx_pad_layout(int v) {"),
        function(menu, "int layout_step(int v, int dir) {"),
        function(menu, "int faces_layout() {"),
        function(menu, "int menu_layout_base() {"),
        function(menu, "int detect_pad_layout() {"),
        function(menu, "int menu_pad_layout_option() {"),
    ))
    with tempfile.TemporaryDirectory(prefix="triforce-layout-auto-menu-") as tmp:
        src = Path(tmp) / "t.cpp"
        src.write_text(FIXTURE.replace("@CODE@", code), encoding="utf-8")
        exe = Path(tmp) / "t.exe"
        subprocess.run([a.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)], check=True)
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        print(r.stdout.strip() or r.stderr.strip())
        check(r.returncode == 0, "the compiled row's functions failed")
    # (the source: the new-profile rule on both sides, Reset to defaults, the option answered, the row's range and hint)
    check(re.search(r'if \(!ini_base\.count\("layout_preset"\) && \(ini_base\.count\("pad_a"\) \|\| ini_base\.count\("pad_b"\) \|\| '
                    r'ini_base\.count\("pad_x"\) \|\|\s*ini_base\.count\("pad_y"\)\)\)\s*opts\.pad_layout = 0;', menu) is not None,
          "menu_init: a file with a face button bound and no layout_preset line is not its own layout")
    check("int pad_layout = 4;" in (ROOT / "gpu" / "vk" / "vk_menu.h").read_text(encoding="utf-8"),
          "the Layout preset's default is not Auto")
    check("pad_layout_read.store(true);" in menu, "menu_init never tells the host the row")
    check("InterlockedExchange(&layout_auto_file, layout == LAYOUT_AUTO || (layout < 0 && !face_lines));" in hid,
          "binds_load: Auto is not a new profile's and layout_preset=4's")
    check("face_lines |= i >= HOS_SW_A && i <= HOS_SW_Y;" in hid, "binds_load: a face button's pad_ line is not noted")
    check(re.search(r"host->bind\(HOS_BIND_PAD, -1, 0, 0\);\s*opts\.pad_layout = kLayoutAuto;", menu) is not None,
          "Reset to defaults does not choose Auto")
    check("if (id == HOS_OPT_PAD_LAYOUT) return menu_pad_layout_option();" in replay, "the renderer does not answer HOS_OPT_PAD_LAYOUT")
    check("enum { HOS_OPT_PAD_LAYOUT = 450 };" in api, "vk_api.h: no HOS_OPT_PAD_LAYOUT")
    check('{TAB_PAGE, "Layout preset", &opts.pad_layout, 0, 4, 1, tx_pad_layout,' in menu, "the row cannot hold Auto")
    check("Follows your first controller" in function(menu, "MENU_HINTS(hn_pad_layout,"), "Auto has no hint")
    check("layout_auto_tick(now, 0);" in function(hid, "static void pads_read("), "the host never looks at the controller for Auto")
    print("PASS: menu_init's and binds_load's new-profile rule, Reset to defaults, the option, the row and its hint")


if __name__ == "__main__":
    main()
