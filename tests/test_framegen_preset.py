"""The Insert menu's two Frame generation rows (options_version 12): the method (Off, Triforce, AMD FSR 3.1, AMD FSR 4, NVIDIA DLSS)
and the multiplier under it (gpu/vk/merged_rows.h). Before, this checked the one merged row that held all of them, and the
Frame generation by row; both are gone.

The menu's own set_row, merged_step, merged_store, merged_sync, framegen_row_sync and framegen_mult_shown are compiled with
small stand-ins and stepped as the arrows step them: the methods offered are those that run here (every combination of AMD FSR 4
and NVIDIA DLSS offered or not), the multiplier row shows for the methods that take one, a choice saves the two keys and
works out the run-time values the renderer reads (opts.framegen, opts.fg_by, opts.dlssg), and the restart is asked for DLSS's
alone. The Frame rate cap keeps its saved key. No game or GPU is needed.
"""
import argparse
import os
import re
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]


def block(text, start):
    opening = text.index("{", start)
    depth = 0
    for at in range(opening, len(text)):
        depth += text[at] == "{"
        depth -= text[at] == "}"
        if depth == 0:
            return text[start:at + 1]
    raise SystemExit("unterminated block at %d" % start)


def definition(text, name):
    match = re.search(re.escape(name) + r"\([^;{]*\)\s*\{", text)
    if not match:
        raise SystemExit("missing definition: " + name)
    return block(text, match.start())


FIXTURE = r"""
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <vector>
#include "@ROOT@/gpu/vk/merged_rows.h"
#include "@ROOT@/gpu/vk/framegen_rows.h"

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); return 1; } } while (0)
#if defined(_WIN32) || defined(TF_TEST_WINDOWS)   /* TF_TEST_WINDOWS: Linux also runs the Windows rule */
constexpr bool kWin = true;   /* ((Triforce) 12-02: NVIDIA DLSS takes a restart on Windows only) */
#else
constexpr bool kWin = false;
#endif
namespace mkwvk {
/* OPTIONS */
Options opts;
/* TABS */
/* ROW */
namespace mr7 = merged_rows;
/* MERGED */
int saves = 0;
void save() { ++saves; }
namespace fps_levels { inline int step(int v, int) { return v; } }   /* ((Triforce) the FPS counter's levels and Auto (this PC): set_row's, not reached here */
void auto_row_set(const int*) {}
/* ((Triforce, 12-08) the Ray tracing row's presets and its page's rows: set_row's, not reached here */
namespace rt_preset { inline int step(int v, int) { return v; } }
void rt_row_set(const int*) {}
void apply_pad_layout(int) {}
constexpr int kLayoutAuto = 4;   /* ((Triforce) the Layout preset's Auto and its order: set_row's, not reached here */
int layout_step(int v, int) { return v; }
bool row_fixed(const int*) { return false; }
int dlss5_step(const int*, int v, int) { return v; }   /* ((Triforce) DLSS 5's rows: set_row's, not reached here */
void dlss5_changed(const int*) {}
bool dlss5_unsaved(const int*) { return false; }   /* ((Triforce) the DLSS 5 preset, not saved: none here */
int upscaler() { return 0; }
unsigned upscalers_available() { return 1; }
namespace ur {
struct Scaling { int upscaler, resolution; };
Scaling step_engine(int, int v, int, unsigned) { return {0, v}; }
Scaling step_resolution(int, int v, int dir) { return {0, v + dir}; }
int snap(int, int value) { return value; }
bool full_scale(int) { return false; }
}
namespace mr { constexpr int kMax = 8; }
void restart_values(int*) {}
struct { int start[8]; void note(const int*) {} } restart_state;
int restart_slot_of(const Row&) { return -1; }   /* (no slot here: the plain value) */
/* ((Triforce, 11-26) the rows taken at Apply: their state told of a change, as the restart's */
void apply_values(int*) {}
struct { void note(const int*) {} } apply_state;
std::atomic<int> res_held{0};   /* ((Triforce, 11-26) restart_value_of's Render resolution kept back: none here */
namespace rt { inline bool scene_capable_unasked() { return false; } }   /* ((Triforce, 12-08) restart_value_of's Ray tracing row: asked */
bool can_mic() { return false; }
void mic_chosen() {}
int output_pick;   // (the Output device row: its device is told to the host, not run here)
bool output_forced() { return false; }
void output_chosen() {}
void prompts_at_once(const Row&) {}
namespace reshade_menu {   // ((Triforce) the ReShade preset rows: their files and presets are the renderer's, not run here
int user_pick;
void preset_chosen() {}
void user_picked() {}
}
struct { unsigned w, h; } remembered_custom{};
bool output_step(int, bool) { return false; }
const char* tx_fg_method(int) { return ""; }
const char* tx_fg_mult(int) { return ""; }
const char* hn_fg_method(int, int) { return ""; }
const char* hn_fg_mult(int, int) { return ""; }
const char* tx_fps_cap(int) { return ""; }
/* (what runs here: AMD FSR 4's frame generation, DLSS frame generation, the card's maker for Low latency) */
bool fsr4_here = false, dlssg_here = false;
namespace fsr4fg { bool offered_known() { return fsr4_here; } }
bool dlssg_offered() { return dlssg_here; }
int dlss_max_here = 4;
int dlssg_max_mult() { return dlss_max_here; }   /* ((Triforce) 12-02: the card's most */
bool renodx_built() { return true; }
bool hdr_renodx_offered() { return true; }   // ((Triforce, 12-05) vk_menu.cpp: RenoDX's shaders and an HDR10 display)
mr7::Vendor latency_vendor() { return mr7::LATENCY_AMD; }
/* LISTS */
/* SYNC */
/* MERGED_FUNCTIONS */
/* INI_KEY */
/* STOPS */
/* RESTART_VALUE */
/* SET_ROW */
}  // namespace mkwvk
using namespace mkwvk;

int main() {
    Row method = /* METHOD_ROW */;
    Row mult = /* MULT_ROW */;
    Row saved_method = /* SAVED_METHOD_ROW */;
    Row saved_mult = /* SAVED_MULT_ROW */;
    Row fps_cap = /* FPS_CAP_ROW */;
    CHECK(std::strcmp(fps_cap.name, "Frame rate cap") == 0);
    CHECK(std::strcmp(ini_key(fps_cap), "frame_rate_cap") == 0);
    CHECK(std::strstr(fps_cap.help, "60 is safest") != nullptr);   /* ((12-06) the owner's words for the row) */
    /* the two rows are merged ones (the saved values have their own, hidden), each under its key; the method asks for the restart */
    CHECK(std::strcmp(method.name, "Frame generation") == 0 && std::strcmp(mult.name, "Frame generation multiplier") == 0);
    CHECK(method.value == &merged.fg_method && method.restart && !ini_row(method));
    CHECK(mult.value == &merged.fg_mult && mult.restart && !ini_row(mult));
    CHECK(std::strcmp(ini_key(method), "frame_generation_method") == 0 && std::strcmp(ini_key(mult), "frame_generation_multiplier") == 0);
    CHECK(saved_method.tab == TAB_HIDDEN && saved_method.value == &opts.fg_method && ini_row(saved_method));
    CHECK(saved_mult.tab == TAB_HIDDEN && saved_mult.value == &opts.fg_mult && ini_row(saved_mult));
    CHECK(std::strcmp(ini_key(saved_method), "frame_generation_method") == 0 && std::strcmp(ini_key(saved_mult), "frame_generation_multiplier") == 0);
    CHECK(opts.framegen == 0 && opts.fg_by == 0 && opts.dlssg == 0 && opts.fg_method == 0 && opts.fg_mult == 1);

    /* every combination of what is offered: the arrows step through Triforce, AMD FSR 3.1, AMD FSR 4 and NVIDIA DLSS where each is
       offered, then Off; the multiplier row shows for the methods that take one */
    for (int combo = 0; combo < 4; combo++) {
        fsr4_here = combo & 1, dlssg_here = combo & 2;
        opts = Options();
        framegen_row_sync();
        merged_sync();
        CHECK(merged.fg_method == mr7::FGM_OFF && !framegen_mult_shown());
        std::vector<int> seen, want = {mr7::FGM_TRIFORCE, mr7::FGM_FSR3};
        if (fsr4_here) want.push_back(mr7::FGM_FSR4);
        if (dlssg_here) want.push_back(mr7::FGM_DLSS);
        want.push_back(mr7::FGM_OFF);
        for (size_t k = 0; k < want.size(); k++) {
            set_row(method, *method.value + 1, 1);
            seen.push_back(merged.fg_method);
            const int m = merged.fg_method;
            CHECK(framegen_mult_shown() == (m == mr7::FGM_TRIFORCE || m == mr7::FGM_FSR3 || m == mr7::FGM_DLSS));
        }
        CHECK(seen == want);
        /* and the other way round from Off: the last offered one */
        set_row(method, *method.value - 1, -1);
        CHECK(merged.fg_method == want[want.size() - 2]);
    }

    /* the run-time values the renderer reads, worked out from the two saved ones; the saved ones keep their own */
    fsr4_here = dlssg_here = true;
    opts = Options();
    framegen_row_sync();
    merged_sync();
    set_row(method, *method.value + 1, 1);   /* Triforce */
    CHECK(opts.fg_method == mr7::FGM_TRIFORCE && opts.fg_mult == 1 && opts.framegen == 1 && opts.fg_by == 0 && opts.dlssg == 0);
    for (int want : {2, 3, 4, 5, 6, 7, 8, 1}) {   /* Auto, then 2x to 8x, round */
        set_row(mult, *mult.value + 1, 1);
        CHECK(opts.fg_mult == want && merged.fg_mult == want && opts.framegen == want && opts.fg_by == 0 && opts.dlssg == 0);
        CHECK(restart_value_of(mult) == 0);
    }
    opts.fg_mult = 6, merged_sync();
    set_row(method, *method.value + 1, 1);   /* AMD FSR 3.1: the multiplier carries over */
    CHECK(opts.fg_method == mr7::FGM_FSR3 && opts.fg_mult == 6 && opts.framegen == 6 && opts.fg_by == 1 && opts.dlssg == 0);
    set_row(method, *method.value + 1, 1);   /* AMD FSR 4: no multiplier, the saved one is left alone */
    CHECK(opts.fg_method == mr7::FGM_FSR4 && opts.fg_mult == 6 && opts.framegen == framegen_rows::FSR4 && opts.fg_by == 0 && opts.dlssg == 0);
    CHECK(!framegen_mult_shown());
    set_row(method, *method.value - 1, -1);  /* back to AMD FSR 3.1: 6x again */
    CHECK(opts.fg_method == mr7::FGM_FSR3 && merged.fg_mult == 6);
    set_row(method, *method.value + 1, 1);
    set_row(method, *method.value + 1, 1);   /* NVIDIA DLSS: 6x shows and runs as the card's 4x, the file keeps 6 */
    CHECK(opts.fg_method == mr7::FGM_DLSS && opts.fg_mult == 6 && merged.fg_mult == 4 && opts.framegen == 0 && opts.fg_by == 0 && opts.dlssg == 3);
    CHECK(restart_value_of(method) == (kWin ? 4 : 0) && restart_value_of(mult) == (kWin ? 4 : 0));   /* the multiplier as shown, not opts.dlssg's 3 */
    for (int want : {2, 3, 4, 2}) {   /* 2x up to the card's most, round (no Auto) */
        set_row(mult, *mult.value + 1, 1);
        CHECK(opts.fg_mult == want && opts.dlssg == want - 1 && opts.framegen == 0);
    }
    set_row(mult, *mult.value - 1, -1);   /* (Left from 2x: the card's most; only the multiplier row saves) */
    CHECK(opts.fg_mult == 4);
    dlss_max_here = 2;   /* an RTX 40: 2x alone */
    framegen_row_sync();
    merged_sync();
    CHECK(merged.fg_mult == 2 && opts.fg_mult == 4);   /* shown as it runs; the file keeps what was saved */
    set_row(mult, *mult.value + 1, 1);
    CHECK(opts.fg_mult == 2 && opts.dlssg == 1);
    dlss_max_here = 4;
    framegen_row_sync();
    set_row(method, *method.value + 1, 1);   /* Off: the multiplier stays, the run-time values go */
    CHECK(opts.fg_method == mr7::FGM_OFF && opts.fg_mult == 2 && opts.framegen == 0 && opts.dlssg == 0 && opts.fg_by == 0);
    CHECK(!framegen_mult_shown());

    /* a saved NVIDIA DLSS where it is not offered (Smooth Motion on, no NGX) shows as Off and is kept; stepping goes from Off */
    dlssg_here = false;
    framegen_row_sync();
    opts.fg_method = mr7::FGM_DLSS, opts.fg_mult = 3, merged_sync();
    CHECK(merged.fg_method == mr7::FGM_OFF && !framegen_mult_shown() && opts.fg_method == mr7::FGM_DLSS && opts.fg_mult == 3);
    const int saves_before = saves;
    merged_sync();
    CHECK(saves == saves_before);   /* (showing never writes the file) */
    set_row(method, *method.value + 1, 1);
    CHECK(opts.fg_method == mr7::FGM_TRIFORCE && opts.fg_mult == 3 && opts.framegen == 3 && opts.dlssg == 0);
    /* a saved AMD FSR 4 where its library does not run: shown as Triforce 2x, kept until stepped, run as before (framegen 9) */
    fsr4_here = false;
    framegen_row_sync();
    opts.fg_method = mr7::FGM_FSR4, opts.fg_mult = 5, merged_sync();
    CHECK(merged.fg_method == mr7::FGM_TRIFORCE && merged.fg_mult == 2 && framegen_mult_shown());
    CHECK(opts.fg_method == mr7::FGM_FSR4 && opts.fg_mult == 5 && opts.framegen == framegen_rows::FSR4);
    set_row(method, *method.value + 1, 1);   /* from Triforce: AMD FSR 3.1, with the shown 2x */
    CHECK(opts.fg_method == mr7::FGM_FSR3 && opts.fg_mult == 5 && merged.fg_mult == 5 && opts.framegen == 5 && opts.fg_by == 1);   /* the saved 5x is shown as it is */
    CHECK(saves > 0);

    /* a method change never writes the saved multiplier; the row shows and runs what the method takes of it */
    fsr4_here = dlssg_here = true;
    dlss_max_here = 4;
    framegen_row_sync();
    const auto go = [&](int to) {   /* the arrows to the method `to` (a step at a time, from where the row is) */
        for (int i = 0; i < 8 && merged.fg_method != to; i++) set_row(method, *method.value + 1, 1);
        CHECK(merged.fg_method == to);
        return 0;
    };
    const auto pick = [&](int x) {   /* the arrows to the multiplier x */
        for (int i = 0; i < 9 && merged.fg_mult != x; i++) set_row(mult, *mult.value + 1, 1);
        CHECK(merged.fg_mult == x);
        return 0;
    };
    /* saved Auto, Triforce -> DLSS: 2x shown and run, file 1 -> FSR 3.1: Auto */
    opts = Options();
    merged_sync();
    go(mr7::FGM_TRIFORCE);
    go(mr7::FGM_FSR3);
    CHECK(opts.fg_mult == 1 && merged.fg_mult == 1);
    go(mr7::FGM_DLSS);
    CHECK(merged.fg_mult == 2 && opts.fg_mult == 1 && opts.dlssg == 1);
    go(mr7::FGM_FSR3);
    CHECK(merged.fg_mult == 1 && opts.fg_mult == 1 && opts.framegen == 1);
    /* saved 6x, Triforce -> DLSS: 4x, file 6 -> Triforce: 6x */
    opts = Options();
    merged_sync();
    go(mr7::FGM_TRIFORCE);
    pick(6);
    CHECK(opts.fg_mult == 6);
    go(mr7::FGM_DLSS);
    CHECK(merged.fg_mult == 4 && opts.fg_mult == 6);
    go(mr7::FGM_OFF);
    go(mr7::FGM_TRIFORCE);
    CHECK(merged.fg_mult == 6 && opts.fg_mult == 6);
    /* saved Auto, on DLSS (2x shown), step the multiplier to 3x: file 3 -> Triforce: 3x */
    opts = Options();
    merged_sync();
    go(mr7::FGM_DLSS);
    CHECK(merged.fg_mult == 2 && opts.fg_mult == 1);
    pick(3);
    CHECK(opts.fg_mult == 3 && opts.dlssg == 2);
    go(mr7::FGM_OFF);
    go(mr7::FGM_TRIFORCE);
    CHECK(merged.fg_mult == 3 && opts.fg_mult == 3);
    /* saved 6x, Triforce -> FSR 4 -> Triforce: 6x */
    go(mr7::FGM_FSR3);
    pick(6);
    go(mr7::FGM_FSR4);
    CHECK(opts.fg_mult == 6);
    go(mr7::FGM_TRIFORCE);
    CHECK(merged.fg_mult == 6 && opts.fg_mult == 6);

    /* the restart rule on what runs, as the menu asks it (Windows only): saved DLSS Auto, open, change nothing -> the same value */
    opts = Options();
    opts.fg_method = mr7::FGM_DLSS, opts.fg_mult = 1;
    merged_sync();
    const int open_auto = restart_value_of(method);
    CHECK(open_auto == restart_value_of(mult) && open_auto == (kWin ? 2 : 0));
    opts.fg_mult = 6;   /* a saved 6x runs as 4x, as a saved 4x */
    merged_sync();
    const int open_six = restart_value_of(mult);
    opts.fg_mult = 4;
    merged_sync();
    CHECK(open_six == restart_value_of(mult));
    pick(3);   /* DLSS 4x -> 3x: another state, on Windows */
    CHECK((restart_value_of(mult) != open_six) == kWin);
    std::puts("PASS: the two Frame generation rows step through what runs here, the multiplier row follows the method, and the cap keeps its key");
}
"""


def fixture(source):
    menu = (source / "gpu" / "vk" / "vk_menu.cpp").read_text(encoding="utf-8")
    header = (source / "gpu" / "vk" / "vk_menu.h").read_text(encoding="utf-8")
    options = re.search(r"struct Options \{.*?\n\};", header, re.S)
    tabs = re.search(r"enum MenuTab \{.*?\};", menu, re.S)
    row = re.search(r"struct Row \{.*?\n\};", menu, re.S)
    if not options or not tabs or not row:
        raise SystemExit("the menu's options, tabs, or row definition is missing")
    fps_cap = re.search(r'\{TAB_PERFORMANCE, "Frame rate cap", &opts\.fps_cap,', menu)   # ((12-06) the Performance tab's)
    if not fps_cap:
        raise SystemExit("missing Frame rate cap row")
    merged = menu[menu.index("struct Merged {"):menu.index("bool is_merged(const int* v)")]
    merged += menu[menu.index("bool is_merged(const int* v)"):].split("\n}\n", 1)[0] + "\n}\n"
    lists = menu[menu.index("int fg_method_list["):menu.index("bool dlssg_offered() {")]
    # (the saved values' own rows: no tab shows them, and the merged row takes the restart for DLSS's)
    for hidden in ('{TAB_HIDDEN, "Frame generation method", &opts.fg_method,', '{TAB_HIDDEN, "Frame generation multiplier", &opts.fg_mult,'):
        if hidden not in menu:
            raise SystemExit("vk_menu.cpp does not keep a merged value under its key: " + hidden)
    for gone in ('"Frame generation by"', '&opts.fg_by,', '"DLSS frame generation"', '&merged.framegen'):
        if gone in menu:
            raise SystemExit("an old Frame generation row is still in the menu: " + gone)
    replacements = {
        "/* OPTIONS */": options.group(0),
        "/* TABS */": tabs.group(0),
        "/* ROW */": row.group(0),
        "/* MERGED */": merged,
        "/* LISTS */": lists,
        "/* SYNC */": definition(menu, "void framegen_row_sync"),
        "/* MERGED_FUNCTIONS */": definition(menu, "bool framegen_mult_shown") + "\n" + definition(menu, "void framegen_runtime") + "\n" + definition(menu, "void merged_sync") + "\n" + definition(menu, "void merged_store") + "\n" +
                                  definition(menu, "int merged_step"),
        "/* STOPS */": definition(menu, "bool stops_at_ends"),
        "/* INI_KEY */": definition(menu, "const char* ini_key") + "\n" + definition(menu, "bool ini_row"),
        "/* RESTART_VALUE */": definition(menu, "int restart_value_of").replace(
            "#ifdef _WIN32", "#if defined(_WIN32) || defined(TF_TEST_WINDOWS)", 1),
        "/* FPS_CAP_ROW */": block(menu, fps_cap.start()),
        "/* SET_ROW */": definition(menu, "void set_row"),
        "/* METHOD_ROW */": block(menu, menu.index('{TAB_PERFORMANCE, "Frame generation", &merged.fg_method,')),
        "/* MULT_ROW */": block(menu, menu.index('{TAB_PERFORMANCE, "Frame generation multiplier", &merged.fg_mult,')),
        "/* SAVED_METHOD_ROW */": block(menu, menu.index('{TAB_HIDDEN, "Frame generation method", &opts.fg_method,')),
        "/* SAVED_MULT_ROW */": block(menu, menu.index('{TAB_HIDDEN, "Frame generation multiplier", &opts.fg_mult,')),
        "@ROOT@": source.as_posix(),
    }
    result = FIXTURE
    for marker, value in replacements.items():
        result = result.replace(marker, value)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=ROOT)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="framegen-preset-") as tmp:
        src = Path(tmp) / "framegen_preset.cpp"
        exe = Path(tmp) / ("framegen_preset.exe" if os.name == "nt" else "framegen_preset")
        src.write_text(fixture(args.source), encoding="utf-8")
        if Path(args.cxx).name.lower() in ("cl", "cl.exe", "clang-cl", "clang-cl.exe"):
            command = [args.cxx, "/nologo", "/std:c++20", "/EHsc", str(src),
                       "/Fo" + str(Path(tmp) / "framegen_preset.obj"), "/Fe" + str(exe)]
        else:
            command = [args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror",
                       str(src), "-o", str(exe)]
        subprocess.run(command, cwd=tmp, check=True)
        subprocess.run([str(exe)], check=True)
        if os.name != "nt":   # the Windows-only restart rule, run here too (it went unchecked off Windows once)
            windows = [command[0], "-DTF_TEST_WINDOWS"] + command[1:]
            subprocess.run(windows, cwd=tmp, check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
