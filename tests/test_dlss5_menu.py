"""The Insert menu's DLSS 5 rows (gpu/vk/vk_menu.cpp, from dlss5_env to the rows' own helpers), compiled with stand-ins for
the renderer and the rest of the menu; no GPU, NGX or game.

- Where they show: DLSS 5 with the file found, an NVIDIA GPU and an Upscaler it runs over (NVIDIA DLSS or DLAA, AMD FSR 3.1
  or FSR 4), not with the game's own, Off or Intel XeSS; its preset, the page's rows and the page's row only while it is On;
  the DLSS 5 model row only on an RTX 50 with both files. RX_VK_DLSS_NR and RX_VK_DLSS_NR_MODEL hold their rows.
- What the renderer is told (dlss5_publish): the rows' values, the model's preset 2 and UI correction, the four strengths
  only at Applied, the DLSS 5 model row as the run started.
- The preset and the Custom set: a row moved makes the preset say Custom and is the set; Default puts the rows back and
  keeps the set; Custom gives it back; with no set the preset row is fixed on Default; the set's options line out and in
  again, each value held to its row's range, a name not known left out; an older file's own values become the set.
- Skin structure's arrows step over the gap after Follows local structure; the four strengths are fixed unless Applied.
- The rows' table: every DLSS 5 row's help starts with [EXPERIMENTAL]; the page's sliders stop at their ends; the keys.

    python -I -B tests/test_dlss5_menu.py [--cxx g++]
"""
import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))   # (python -I leaves the check's own folder off the path)
from srccut import between  # noqa: E402

FIXTURE = r'''
#include <algorithm>
#include <cassert>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include "gpu/vk/dlss_nr_settings.h"
#include "gpu/vk/dlss_nr_support.h"
#include "gpu/vk/upscaler_rows.h"
namespace mkwvk {
namespace ur = upscaler_rows;
struct Options {
    int dlss5 = 0, dlss5_resolution = 65, dlss5_detail = 164, dlss5_colour = 126, dlss5_style = 2, dlss5_strengths = 2,
        dlss5_intensity = 162, dlss5_local_structure = 122, dlss5_local_tone = 114, dlss5_skin = 74, dlss5_auto_mask = 1,
        dlss5_highlight = 17, dlss5_model = 0;
} opts;
enum MenuTab { TAB_GRAPHICS = 1, TAB_DLSS5 = 20 };
// (the renderer, as the menu sees it)
enum DlssNrStatus { NR_WAITING, NR_ACTIVE, NR_PENDING, NR_FAILED };
struct DlssNrControls {
    bool requested = false;
    dlss_nr::Settings model;
    int detail = 100, color = 100, highlight = 20, debug = 0, scale = 100, model_file = 0;
};
DlssNrControls told;
int publishes = 0, retries = 0;
void dlss_nr_publish(const DlssNrControls& c) { told = c, publishes++; }
void dlss_nr_retry() { retries++; }
bool offered = true, model_offered = false;
bool dlss_nr_offered() { return offered; }
bool dlss_nr_model_offered() { return model_offered; }
dlss_nr::Issue issue = dlss_nr::Issue::none;
dlss_nr::Issue dlss_nr_issue() { return issue; }
DlssNrStatus status = NR_ACTIVE;
DlssNrStatus dlss_nr_status() { return status; }
int up = ur::DLSS;
int upscaler() { return up; }
void game_size(float, uint32_t& w, uint32_t& h) { w = 3840, h = 2160; }
const char* tx_onoff(int v) { return v ? "On" : "Off"; }
@@BLOCK@@
}  // namespace mkwvk
using namespace mkwvk;
static void reset_rows() { opts = Options{}; dlss5_custom_set = Dlss5Preset{}; dlss5_has_custom = false; dlss5_preset_ui = 0; }
/// A row set as set_row sets it: its next value from the arrows, cut to its ends, then the change told
static void step(int* value, int lo, int hi, int dir, int stride = 1) {
    if (dlss5_fixed(value)) return;
    int v = dlss5_step(value, *value + dir * stride, dir);
    if (dlss5_slider_like(value)) v = std::clamp(v, lo, hi);
    *value = v > hi ? lo : v < lo ? hi : v;
    dlss5_changed(value);
}
int main() {
    // where the rows show
    reset_rows();
    for (int u : {(int)ur::DLSS, (int)ur::DLAA, (int)ur::FSR3, (int)ur::FSR3_AA, (int)ur::FSR4, (int)ur::FSR4_AA}) {
        up = u;
        assert(dlss5_shown(&opts.dlss5, TAB_GRAPHICS));
    }
    for (int u : {(int)ur::GAME, (int)ur::OFF, (int)ur::XESS, (int)ur::XESS_AA}) {
        up = u;
        assert(!dlss5_shown(&opts.dlss5, TAB_GRAPHICS));
    }
    up = ur::DLSS;
    offered = false;
    assert(!dlss5_shown(&opts.dlss5, TAB_GRAPHICS));   // (no file, not NVIDIA, no DLSS in the build: no row, no line)
    offered = true;
    assert(!dlss5_shown(&dlss5_preset_ui, TAB_DLSS5) && !dlss5_shown(&opts.dlss5_detail, TAB_DLSS5));   // (Off: the first alone)
    opts.dlss5 = 1;
    assert(dlss5_shown(&dlss5_preset_ui, TAB_DLSS5) && dlss5_shown(&opts.dlss5_detail, TAB_DLSS5));
    assert(!dlss5_shown(&opts.dlss5_model, TAB_DLSS5));   // (the model row: an RTX 50 with both files alone)
    model_offered = true;
    assert(dlss5_shown(&opts.dlss5_model, TAB_DLSS5));
    model_offered = false;
    // what the renderer is told
    dlss5_publish();
    assert(told.requested && told.model.preset == 2 && told.model.ui == 1 && told.model.strengths == 1);
    assert(told.model.intensity == 162 && told.model.structure == 122 && told.model.tone == 114 && told.model.skin == 74);
    assert(told.model.style == 2 && told.model.mask == 1 && told.detail == 164 && told.color == 126 && told.highlight == 17);
    assert(told.scale == 65 && told.model_file == 0);
    opts.dlss5_strengths = 1;
    dlss5_publish();
    assert(!told.model.strengths);   // (Model defaults: the model's own)
    // the four strengths fixed unless Applied; Skin structure's arrows over the gap
    assert(dlss5_fixed(&opts.dlss5_intensity) && dlss5_fixed(&opts.dlss5_skin) && !dlss5_fixed(&opts.dlss5_detail));
    opts.dlss5_strengths = 2;
    assert(!dlss5_fixed(&opts.dlss5_intensity));
    opts.dlss5_skin = 0;
    step(&opts.dlss5_skin, -100, 200, -1, 2);
    assert(opts.dlss5_skin == -100 && !std::strcmp(tx_dlss5_skin(opts.dlss5_skin), "Follows local structure"));
    step(&opts.dlss5_skin, -100, 200, -1, 2);
    assert(opts.dlss5_skin == -100);   // (its end)
    step(&opts.dlss5_skin, -100, 200, 1, 2);
    assert(opts.dlss5_skin == 0);
    opts.dlss5_skin = 200;
    step(&opts.dlss5_skin, -100, 200, 1, 2);
    assert(opts.dlss5_skin == 200);
    assert(!std::strcmp(tx_hundredths(164), "1.64") && !std::strcmp(tx_dlss5_guard(17), "1.7x"));
    assert(!std::strcmp(tx_dlss5_resolution(65), "65% (2496x1408)"));
    // the preset and the Custom set
    reset_rows();
    opts.dlss5 = 1;
    assert(dlss5_is_default() && !std::strcmp(tx_dlss5_preset(0), "Default") && dlss5_fixed(&dlss5_preset_ui));
    assert(dlss5_custom_text().empty());   // (no set: no line)
    const int before = publishes;
    step(&opts.dlss5_detail, 0, 200, 1, 2);   // (a row moved by hand: Custom, and the set)
    assert(publishes == before + 1 && told.detail == 166);
    assert(!std::strcmp(tx_dlss5_preset(0), "Custom") && !dlss5_fixed(&dlss5_preset_ui) && dlss5_preset_ui == 1);
    step(&dlss5_preset_ui, 0, 1, 1);   // (Default: the rows back, the set kept)
    assert(dlss5_is_default() && opts.dlss5_detail == 164 && dlss5_preset_ui == 0 && !dlss5_fixed(&dlss5_preset_ui));
    step(&dlss5_preset_ui, 0, 1, -1);   // (Custom: the set back, either way)
    assert(opts.dlss5_detail == 166 && dlss5_preset_ui == 1);
    step(&dlss5_preset_ui, 0, 1, 1);
    step(&opts.dlss5_colour, 0, 200, 1, 2);   // (a row changed while on Default: a new set)
    assert(opts.dlss5_detail == 164 && opts.dlss5_colour == 128);
    step(&opts.dlss5_colour, 0, 200, -1, 2);   // (back to every Default value: the set there was is kept)
    assert(dlss5_is_default() && dlss5_has_custom && dlss5_custom_set.colour == 128 && dlss5_custom_set.detail == 164);
    // the set's line out and in again
    const std::string line = dlss5_custom_text();
    assert(line == "resolution:65,detail:164,colour:128,style:2,strengths:2,intensity:162,local_structure:122,local_tone:114,"
                   "skin:74,auto_mask:1,highlight:17");
    reset_rows();
    dlss5_custom_read((line + "\r\n").c_str());
    assert(dlss5_has_custom && dlss5_custom_set.colour == 128 && dlss5_is_default());
    step(&dlss5_preset_ui, 0, 1, 1);
    assert(opts.dlss5_colour == 128);
    reset_rows();
    dlss5_custom_read("detail:999,skin:-500,style:x,unknown:5,highlight:3 ,resolution:50");
    assert(dlss5_custom_set.detail == 200 && dlss5_custom_set.skin == -100 && dlss5_custom_set.style == 2 &&
           dlss5_custom_set.highlight == 10 && dlss5_custom_set.resolution == 50);
    reset_rows();
    dlss5_custom_read("detail:164");   // (the Default preset's values: no set)
    assert(!dlss5_has_custom);
    reset_rows();
    opts.dlss5_style = 0;   // (an older file's own values, no line: they are the set once asked)
    assert(!dlss5_custom_text().empty() && dlss5_custom_set.style == 0);
    std::puts("PASS");
}
'''


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    menu = (ROOT / "gpu" / "vk" / "vk_menu.cpp").read_text(encoding="utf-8")
    failed = []
    block = between(menu, "/// RX_VK_DLSS_NR=1 or 0: DLSS 5 On or Off for this run", "MENU_HINTS(hn_ultrawide,")
    # (the page's sliders as is_slider and stops_at_ends tell them: TAB_DLSS5's rows of more than three values)
    for fn in ("bool is_slider(const Row& r) {", "bool stops_at_ends(const Row& r) {"):
        line = menu[menu.index(fn):].split("\n", 1)[0]
        if "(r.tab == TAB_DLSS5 && r.hi > 2)" not in line:
            failed.append("%s does not take the DLSS 5 page's sliders" % fn)
    block += "\nbool dlss5_slider_like(const int* v) { return v == &opts.dlss5_detail || v == &opts.dlss5_colour || " \
             "v == &opts.dlss5_skin; }\n"
    # the rows' table: every DLSS 5 row's help starts with [EXPERIMENTAL], their keys as saved
    table = menu[menu.index("Row rows[] = {"):]
    table = table[:table.index("\n};")]
    rows = re.findall(r'\{TAB_(?:GRAPHICS|DLSS5), ("[^"]+"|kDlss5Row), [^,]+, [^,]+, [^,]+, [^,]+, \w+,\s*(?://[^\n]*\s*)?((?:"(?:[^"\\]|\\.)*"\s*)+)',
                      table)
    dlss5 = [(n.strip('"'), re.sub(r'"\s*"', "", h.strip())[1:-1]) for n, h in rows
             if n.startswith('"DLSS 5') or n == "kDlss5Row" or "TAB_DLSS5, " + n in table]
    if len(dlss5) < 15:
        failed.append("the DLSS 5 rows were not all found in the table (%d)" % len(dlss5))
    for name, help_text in dlss5:
        if not help_text.startswith("[EXPERIMENTAL]"):
            failed.append("%s's help does not start with [EXPERIMENTAL]" % name)
    for key in ("dlss5", "dlss5_resolution", "dlss5_detail", "dlss5_colour", "dlss5_style", "dlss5_strengths", "dlss5_intensity",
                "dlss5_local_structure", "dlss5_local_tone", "dlss5_skin", "dlss5_auto_mask", "dlss5_highlight", "dlss5_model"):
        if '", "%s"}' % key not in menu:
            failed.append("no options key %s" % key)
    if 'put("dlss5_custom", custom)' not in menu or 'key == "dlss5_custom"' not in menu or \
            'if (!strncmp(text, "dlss5_custom=", 13)) dlss5_custom_read(text + 13)' not in menu:
        failed.append("the Custom set's line is not written by save() once, or not read back whole by menu_init")
    with tempfile.TemporaryDirectory(prefix="dlss5-menu-") as tmp:
        cpp, exe = Path(tmp) / "menu.cpp", Path(tmp) / "menu.exe"
        cpp.write_text(FIXTURE.replace("@@BLOCK@@", block), encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-Wno-unused-parameter",
                        "-I" + str(ROOT), str(cpp), "-o", str(exe)], check=True)
        out = subprocess.run([str(exe)], capture_output=True, encoding="utf-8")
        if out.returncode or "PASS" not in out.stdout:
            failed.append("the rows' rules: " + out.stdout + out.stderr)
    if failed:
        raise SystemExit("FAIL:\n" + "\n".join(failed))
    print("PASS: the DLSS 5 rows show where it runs, tell the renderer, and the preset keeps and gives back the Custom set")


if __name__ == "__main__":
    main()
