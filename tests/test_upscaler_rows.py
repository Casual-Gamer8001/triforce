"""The Insert menu's scaling rows: the Upscaler (opts.dlss: the game's own, NVIDIA DLSS and DLAA, AMD FSR 3.1, AMD FSR 4 and
its native AA) and the Render resolution's steps for it (gpu/vk/upscaler_rows.h), their order on the Graphics tab, options
files from before still loading, and their help (why DLSS or FSR 4 is not offered, that Sharpness sharpens DLSS's 3D). No game or GPU
required.

python -I -B tests/test_upscaler_rows.py [--cxx g++]
"""
import argparse
import re
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def function(source, start):
    """A function's body from its first line to its closing brace at the start of a line"""
    at = source.find(start)
    if at < 0:
        raise SystemExit("%s is missing" % start.rstrip(" {("))
    body = source[at:]
    return body[:body.index("\n}\n")]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    menu = (ROOT / "gpu" / "vk" / "vk_menu.cpp").read_text(encoding="utf-8")
    # ((Triforce, options_version 7) the Graphics tab's groups: Upscaling (the Upscaler, the DLSS model, the Render resolution,
    # Upscale before bloom, Sharpness), Anti-aliasing, Frame generation, Frame rate & latency; the Output resolution is the
    # Display tab's Screen group's, before them all. The Window scaling filter is gone: the sizes choose it)
    # ((Triforce, 12-06) the Graphics tab's Resolution group, then the Performance tab's Frame rate and Frame generation groups)
    order = ['"Output resolution", &opts.output_res', 'MENU_HEADING(TAB_GRAPHICS, "Resolution")', '"Render resolution", &opts.resolution',
             '"Upscaler", &opts.dlss', '"DLSS model", &opts.dlss_model', '"Sharpness", &opts.sharpness',
             '"Upscale before bloom", &opts.upscale_pre',
             'MENU_HEADING(TAB_PERFORMANCE, "Frame rate")', '"Frame pacing", &merged.pacing', '"Low latency", &merged.latency',
             'MENU_HEADING(TAB_PERFORMANCE, "Frame generation")', '"Frame generation", &merged.fg_method',
             '"Frame generation multiplier", &merged.fg_mult']
    at = [menu.find(row) for row in order]
    if -1 in at:
        raise SystemExit("vk_menu.cpp: a scaling row is missing: " + order[at.index(-1)])
    if at != sorted(at):
        raise SystemExit("vk_menu.cpp: the scaling rows are not in the picture's order")
    if '"NVIDIA DLSS", &opts.' in menu or '"AMD FSR 4", &opts.' in menu or "&opts.upscale," in menu:
        raise SystemExit("vk_menu.cpp: DLSS or FSR has a row of its own beside the Upscaler, or the window's filter is back")
    # saved options: the renamed rows keep their keys (data, so read from the source)
    key = function(menu, "const char* ini_key(const Row& r) {")
    for value, name in (("opts.resolution", "resolution"), ("opts.dlss", "dlss")):
        if not re.search(r"&%s\)\s*return\s*\"%s\"" % (re.escape(value), name), key):
            raise SystemExit("ini_key: %s is not saved as %s (an options file from before would lose it)" % (value, name))
    # the menu's rules are upscaler_rows.h's, checked by behaviour in test_upscaler_rows.cpp: here only that the menu uses them
    uses = {
        "row_fixed": ("ur::upscaler_fixed(", "ur::model_fixed("),
        "row_shown": ("ur::upscaler_shown(true)", "ur::model_shown(dlss_built())",   # ((Triforce) 11-24: Off runs everywhere)
                      "ur::is_dlss(up)"),
        "set_row": ("ur::step_engine(", "ur::step_resolution(", "ur::snap(", "row_fixed("),
    }
    for name, calls in uses.items():
        body = function(menu, "%s %s(" % ("void" if name == "set_row" else "bool", name))
        for call in calls:
            if call not in body:
                raise SystemExit("%s does not use %s (upscaler_rows.h)" % (name, call))
    # the help: a row's own, then a line for the value chosen (Row::hint). The Upscaler's says why DLSS is not offered, and
    # DLSS's values that Sharpness sharpens their 3D before the HUD ((Triforce, S7) no longer "set Sharpness to around 80%",
    # which was the window's sharpening, the HUD with it)
    upscaler = function(menu, "const char* hn_upscaler(int v, int variant) {")
    # ((Triforce, 12-06) in a player's words: no switch's name, the card or the file to get)
    for why in ("not in this build", "turned off by a launch setting", "NVIDIA RTX graphics card", "newer NVIDIA driver",
                "its files weren't found", "(int)dlss_why()", "AMD's files weren't found", "Radeon RX 6000, 7000 or 9000",
                "(int)fsr4_why()"):
        if why not in upscaler:
            raise SystemExit("hn_upscaler: the help no longer says why DLSS or FSR is not offered (%s)" % why)
    # ((Triforce, options_version 7) no upscaler's line tells the player what to set Sharpness to: that is the Sharpness row's.
    # The Upscaler's lines are one per engine (DLAA reads as DLSS's), and DLSS's says Sharpness sharpens its 3D before the HUD)
    resolution = function(menu, "const char* hn_resolution(int v, int variant) {")
    if "Sharpness to" in upscaler or "Sharpness to" in resolution or "80%" in upscaler or "upscaler()" not in resolution:
        raise SystemExit("hn_upscaler or hn_resolution: a line still asks for a Sharpness, or not for the Upscaler shown")
    # ((Triforce) and Intel XeSS's line, which goes through the same RCAS; ((12-06)) said once, by the Sharpness row's own line
    # while an upscaler sharpens: hn_sharpness)
    sharp = function(menu, "const char* hn_sharpness(int v, int variant) {")
    if "sharpens the 3D before the HUD" not in sharp or "temporal_sharpens_3d()" not in sharp or "v = ur::engine(v);" not in upscaler:
        raise SystemExit("hn_sharpness: the Sharpness row's line does not say that the upscaler sharpens its 3D before the HUD")
    measure = function(menu, "float measure_help(ui::Ctx& c, float width, int tab) {")   # ((12-06) a tab's or a page's rows)
    if "r.hint(v, k)" not in measure:
        raise SystemExit("measure_help leaves the values' lines out: the help's room would jump as a value changes")
    for row, hint in (('"Upscaler", &opts.dlss', "hn_upscaler"), ('"DLSS model", &opts.dlss_model', "hn_dlss_model"), ('"Render resolution", &opts.resolution', "hn_resolution"),
                      ('"Low latency", &merged.latency', "hn_latency"), ('"Frame generation", &merged.fg_method', "hn_fg_method"),
                      ('"Frame generation multiplier", &merged.fg_mult', "hn_fg_mult")):
        entry = menu[menu.index(row):]
        if hint not in entry[:entry.index("},")]:
            raise SystemExit("vk_menu.cpp: %s has no %s" % (row.split(",")[0], hint))
    # the DLSS model row: not the Quality preset's (preset_exempt), no restart, and its preset is what DLSS is made with
    model = menu[menu.index('"DLSS model", &opts.dlss_model'):]
    if not model[:model.index("},")].rstrip().endswith("hn_dlss_model, false, true"):
        raise SystemExit("vk_menu.cpp: the DLSS model row takes a restart or turns the Quality preset to Custom")
    # the window's filter's sizes: only from the game's frames. The start-up screen is drawn at the window's size
    # (present_image with no source): taken as the picture's, the filter would follow it
    replay = (ROOT / "gpu" / "vk" / "vk_replay.cpp").read_text(encoding="utf-8")
    present = function(replay, "void present_image(")
    note = present.index("menu_note_present_sizes(")
    if "if (src) {" not in present[:note] or present.rindex("if (src) {", 0, note) < present.rindex("\n    }", 0, note):
        raise SystemExit("present_image: the start-up screen's frames (no src) count as the game's picture for the filter row")
    dlss = (ROOT / "gpu" / "vk" / "vk_dlss.cpp").read_text(encoding="utf-8")
    feature = function(dlss, "int prepare(")
    # ((Triforce, 12-08) the preset of the feature's own mode: the K row's E under 9 GB in Quality alone, cnn_for_vram)
    if ("wanted_preset(model, s.feature_quality)" not in feature or "s.feature_preset == kept_preset" not in feature
            or "wanted_preset(model, quality)" not in feature):
        raise SystemExit("vk_dlss.cpp: DLSS's feature is not made again for another DLSS model")
    wanted = function(dlss, "unsigned wanted_preset(unsigned model, bool quality) {")
    if "upscaler_rows::dlss_preset((int)model" not in wanted:
        raise SystemExit("vk_dlss.cpp: the DLSS model row (and RX_VK_DLSS_PRESET over it) is not the preset asked for")
    # ((Triforce, 11-22, the performance audit's PRESENT-36) the K row's CNN preset on a card under 7 GB (12-08: under 9 GB in
    # Quality's mode): DLSS's preset and the menu's row ask the same functions for the card's memory, which is 0 (K as chosen)
    # unless RX_VK_DLSS_CNN_VRAM=1, and for the feature's mode
    if ("const uint64_t vram = dlss_cnn_vram();" not in wanted
            or "upscaler_rows::dlss_preset((int)model, env && *env ? env : nullptr, vram, quality)" not in wanted):
        raise SystemExit("vk_dlss.cpp: wanted_preset does not ask dlss_cnn_vram() for the card's memory")
    text = function(menu, "const char* tx_dlss_model(int v) {")
    if ('if (ur::cnn_for_vram(v, dlss_cnn_vram(), dlss_feature_quality())) return "CNN (E)";' not in text
            or text.index("dlss_preset_env()") > text.index("dlss_cnn_vram()")):
        raise SystemExit("vk_menu.cpp: the DLSS model row does not read CNN (E) where DLSS draws with it, after RX_VK_DLSS_PRESET")
    hint = function(menu, "const char* hn_dlss_model(int v, int variant) {")
    if ("ur::cnn_for_vram(v, dlss_cnn_vram()) ? 2" not in hint or "ur::cnn_for_vram(v, dlss_cnn_vram(), dlss_feature_quality()) ? 3 : 0" not in hint
            or "if (variant == 2) return v == ur::MODEL_K ? cnn : nullptr;" not in hint
            or "if (variant == 3) return v == ur::MODEL_K ? cnn_quality : nullptr;" not in hint
            or "under 7 GB" not in hint or "under 9 GB" not in hint):
        raise SystemExit("vk_menu.cpp: the DLSS model row's help does not say why it reads CNN (E)")
    if "bool dlss_feature_quality() { return false; }" not in dlss[dlss.index("#else  // (no NGX SDK in this build"):]:
        raise SystemExit("vk_dlss.cpp: dlss_feature_quality is not in a build without DLSS")
    vram = function(dlss, "uint64_t dlss_cnn_vram() {")
    if ('static const bool on = env_switch("RX_VK_DLSS_CNN_VRAM") == 1;' not in vram or "return on ? device_vram_bytes() : 0;" not in vram
            or dlss.index("uint64_t dlss_cnn_vram() {") < dlss.index("#else  // (no NGX SDK in this build")):
        raise SystemExit("vk_dlss.cpp: dlss_cnn_vram is not off unless RX_VK_DLSS_CNN_VRAM=1, or not in a build without DLSS")
    if "NVSDK_NGX_DLSS_Hint_Render_Preset_E == upscaler_rows::kPresetE" not in feature:
        raise SystemExit("vk_dlss.cpp: preset E's number is not checked against NVIDIA's")
    if "uint64_t device_vram_bytes();" not in (ROOT / "gpu" / "vk" / "vk_internal.h").read_text(encoding="utf-8"):
        raise SystemExit("vk_internal.h does not declare device_vram_bytes")
    if "uint64_t dlss_cnn_vram();" not in (ROOT / "gpu" / "vk" / "vk_dlss.h").read_text(encoding="utf-8"):
        raise SystemExit("vk_dlss.h does not declare dlss_cnn_vram")
    if "| `RX_VK_DLSS_CNN_VRAM=1` |" not in (ROOT / "docs" / "development.md").read_text(encoding="utf-8"):
        raise SystemExit("docs/development.md has no row for RX_VK_DLSS_CNN_VRAM")
    temporal = (ROOT / "gpu" / "vk" / "vk_temporal.cpp").read_text(encoding="utf-8")
    mode = function(temporal, "int temporal_mode_of(int choice, bool now) {")   # ((Triforce, 11-26) temporal_mode's, for a choice)
    if "dlss_why() != DLSS_OK" not in mode or "fsr4_why() != FSR_OK" not in mode:
        raise SystemExit("temporal_mode asks for an engine where it cannot run (DLAA or FSR 4's native AA would hold the 3D at "
                         "full scale for nothing)")
    if "std::clamp(" in mode:
        raise SystemExit("temporal_mode clamps the row's value: FSR 3.1 (3) would run on the chain")
    if "fsr3_wanted_of(choice, now)" not in mode:
        raise SystemExit("temporal_mode runs DLSS or FSR 4 while FSR 3.1 upscales (two upscalers, two jitters)")
    fsr3 = (ROOT / "gpu" / "vk" / "vk_fsr3.cpp").read_text(encoding="utf-8")
    if "!temporal_env_chosen()" not in function(fsr3, "bool fsr3_wanted_of(int choice, bool now) {"):
        raise SystemExit("fsr3_wanted: a saved FSR 3.1 drops RX_VK_DLSS / RX_VK_FSR4, which go over the row")
    chosen = function(temporal, "bool temporal_env_chosen() {")
    if "dlss_why() == DLSS_OK" not in chosen or "fsr4_why() == FSR_OK" not in chosen:
        raise SystemExit("temporal_env_chosen: a switch for an engine that cannot run here leaves the game's own, not the saved FSR 3.1")
    # FSR 3.1 and FSR 4 are offered where they run, and the row steps over what does not run here
    available = function(menu, "unsigned upscalers_available() {")
    if "fsr3::supported()" not in available:
        raise SystemExit("upscalers_available does not ask vk_fsr3.cpp whether FSR 3.1 runs here")
    if "fsr4_why() == FSR_OK" not in available:
        raise SystemExit("upscalers_available does not ask vk_fsr4.cpp whether FSR 4 runs here")
    if "upscalers_available()" not in function(menu, "void set_row(") or "upscalers_available()" not in function(menu, "bool row_fixed("):
        raise SystemExit("the Upscaler row does not step over (or fix on) what runs here")
    with tempfile.TemporaryDirectory(prefix="upscaler-rows-") as tmp:
        exe = Path(tmp) / "upscaler-rows"
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror",
                        str(ROOT / "tests" / "test_upscaler_rows.cpp"), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
