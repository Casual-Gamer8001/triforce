"""NVIDIA DLSS's small checks (gpu/vk/dlss_checks.h): which scene sizes DLSS takes for an output (the handheld profile's
512x288 at Ultra Performance too, which a fixed 640x360 floor turned away), and Linux paths for NGX: which are ASCII (NGX's
Linux library takes only those; the others go to it as /proc/self/fd/<n>), and UTF-8 decoded (accents, CJK, bytes that are
not UTF-8). Built as C++ and run; also that vk_dlss.cpp and vk_draw.cpp use them. No game,
GPU or NVIDIA SDK required.

python -I -B tests/test_dlss_checks.py [--cxx g++]
"""
import argparse
import re
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def check_sources():
    dlss = (ROOT / "gpu" / "vk" / "vk_dlss.cpp").read_text(encoding="utf-8")
    draw = (ROOT / "gpu" / "vk" / "vk_draw.cpp").read_text(encoding="utf-8")
    # (the frame chain DLSS and FSR share: the scene camera and the actor motion)
    chain = (ROOT / "gpu" / "vk" / "vk_temporal.cpp").read_text(encoding="utf-8")
    # (no fixed floor on the scene's size: it follows the output)
    for name, src in (("vk_dlss.cpp", dlss), ("vk_draw.cpp", draw), ("vk_temporal.cpp", chain)):
        assert not re.search(r"\b(width|height)\s*<\s*(640|360)\b", src), name + ": a fixed scene size floor"
    assert "!temporal_scene_size(width, height)" in chain, "temporal_note_scene_draw: the output's sizes"
    assert "!temporal_scene_size(at.width, at.height)" in draw, "skin_check: the output's sizes"
    # (the Linux wide(): decoded, not each byte widened)
    widened = [l.strip() for l in dlss.splitlines() if "std::wstring(s.begin(), s.end())" in l]
    assert widened == ["if (dlss_checks::ascii(s)) return std::wstring(s.begin(), s.end());"], \
        "wide(): bytes widened one by one only for ASCII paths"
    assert "dlss_checks::utf8_to_wide(s, &bad)" in dlss, "wide(): UTF-8 decoded"
    # (NGX's Linux library converts its wide paths back in the "C" locale, ASCII only: a folder named otherwise goes to it
    # as /proc/self/fd/<n>)
    assert "dlss_checks::ascii(s)" in dlss and '"/proc/self/fd/"' in dlss, "wide(): non-ASCII folders by descriptor"
    # ((Triforce, 11-21, the performance audit's PRESENT-37) prepare reads the DLSS model row's preset only through the settle
    # rule, before it asks whether the feature there is can be used: a preset stepped past makes no feature
    prepare = dlss[dlss.index("int prepare(VkCommandBuffer cmd"):]
    prepare = prepare[:prepare.index("\n}\n")]
    # ((Triforce, 12-08) the row's value settled, not the preset: the K row's preset follows the feature's mode with
    # RX_VK_DLSS_CNN_VRAM=1, upscaler_rows.h cnn_for_vram)
    assert prepare.count("opts.dlss_model") == 1, "prepare: the row's value read past the settle rule"
    settle = ("const unsigned model = s.settle.pick((unsigned)opts.dlss_model, s.feature_model, s.feature != nullptr, texture_frame_no(),\n"
              "                                         settle_frames);")
    assert settle in prepare and prepare.index(settle) < prepare.index("const bool same_feature ="), \
        "prepare: the row's value is not the settle rule's, or is picked after the feature's reuse test"
    assert "const unsigned kept_preset = wanted_preset(model, s.feature_quality);" in prepare and \
        "s.feature_preset == kept_preset" in prepare, "prepare: the feature there is not compared with its own mode's preset"
    assert prepare.index("const bool quality = mode == NVSDK_NGX_PerfQuality_Value_MaxQuality;") < prepare.index("const uint64_t key =") and \
        "const unsigned preset = wanted_preset(model, quality);" in prepare, "prepare: the new feature's preset is not its mode's"
    assert ("NVSDK_NGX_Parameter_SetUI(s.params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality, wanted_preset(model, true));"
            in prepare), "prepare: Quality's hint is not Quality's preset"
    assert "s.feature_model = model, s.feature_quality = quality;" in prepare, "prepare: the feature's row value and mode are not kept"
    assert 'dlss_checks::settle_frames(getenv("RX_VK_DLSS_MODEL_SETTLE"))' in prepare, "prepare: no RX_VK_DLSS_MODEL_SETTLE"
    assert "dlss_checks::PresetSettle settle;" in dlss, "vk_dlss.cpp: the settle rule's state is not kept with the feature"
    # ((Triforce) the quality mode the Render resolution row asks for: settled as the preset, before the reuse test, which a
    # change of it fails; the row's own mode first among the scaled ones; kept with the feature)
    mode = ("const unsigned mode_now = s.mode_settle.pick(wanted, s.feature_wanted, s.feature != nullptr, texture_frame_no(), "
            "settle_frames);")
    assert mode in prepare and prepare.index(mode) < prepare.index("const bool same_feature ="),         "prepare: the Render resolution row's quality mode is not settled before the feature's reuse test"
    assert "dlss_checks::mode_wanted(resolution_scale())" in prepare, "prepare: the row's quality mode is not asked"
    assert "s.feature_hdr == hdr && !other_mode;" in prepare, "prepare: another quality mode does not make the feature again"
    assert prepare.index("order[n++] = asked[wanted < 5 ? wanted : 0];") < prepare.index("dlss_checks::mode_for(ranges"),         "prepare: the row's own mode is not first among the ranges"
    assert "s.feature_wanted = wanted;" in prepare, "prepare: the feature's quality mode is not kept"
    # ((Triforce, 11-22, the performance audit's PRESENT-38) the mode is found by mode_for, with its slack unless the switch
    # says strict, and the feature there is is let go only after a mode took the size: a refused size keeps it
    order = [prepare.find(n) for n in (
        'static const bool slack_env = !(getenv("RX_VK_DLSS_MODE_SLACK") && atoi(getenv("RX_VK_DLSS_MODE_SLACK")) == 0);',
        'dlss_checks::mode_for(ranges, nmodes, rw, rh, ow, oh, slack_env && !lab_ab::on("dlssstrict"), &widened);',
        'snprintf(refused[at], sizeof refused[at], "no DLSS mode takes the render size %ux%u for %ux%u", rw, rh, ow, oh);',
        'if (s.refused == key) return *fail = "its feature was not made", 0;',
        "temporal_later([old] { NVSDK_NGX_VULKAN_ReleaseFeature(old); });",
        "NGX_VULKAN_CREATE_DLSS_EXT(cmd, 1, 1, &s.feature, s.params, &cp);")]
    assert min(order) >= 0 and order == sorted(order), \
        "prepare: the mode is not found by mode_for before the old feature is let go (%s)" % order
    assert prepare.count("NVSDK_NGX_VULKAN_ReleaseFeature(old)") == 1, "prepare: the old feature is let go in a second place"
    assert "max_w = std::max<unsigned>(r.max_w, rw), max_h = std::max<unsigned>(r.max_h, rh);" in prepare, \
        "prepare: a size taken by the slack is not kept in the feature's range (it would be made again every frame)"
    assert "`RX_VK_DLSS_MODE_SLACK=0`" in (ROOT / "docs" / "development.md").read_text(encoding="utf-8"), \
        "docs/development.md: RX_VK_DLSS_MODE_SLACK is not in the switches table"
    assert "`RX_VK_DLSS_MODEL_SETTLE=<frames>`" in (ROOT / "docs" / "development.md").read_text(encoding="utf-8"), \
        "docs/development.md: RX_VK_DLSS_MODEL_SETTLE is not in the switches table"

    # ((Triforce) 12-02) the Frame generation row's NVIDIA DLSS method goes through the rule, with NGX's answer and Smooth Motion
    menu = (ROOT / "gpu" / "vk" / "vk_menu.cpp").read_text(encoding="utf-8")
    offered = menu[menu.index("bool dlssg_offered() {"):]
    offered = offered[:offered.index("\n}\n")]
    assert "dlss_checks::dlssg_offered(" in offered, "dlssg_offered: not the rule's"
    assert "dlss_fg_available()" in offered and 'getenv("NVPRESENT_ENABLE_SMOOTH_MOTION")' in offered, \
        "dlssg_offered: NGX's answer or the Smooth Motion switch is not read"
    assert "dlss_checks::dlssg_offered(\n        linux_build," in offered, "dlssg_offered: the rule is not given linux_build"
    for streamline in ("mkwvk::dlssg::built()", "mkwvk::dlssg::asked()"):   # (Streamline's answers: Windows only)
        assert offered.count(streamline) == offered.count("!linux_build && " + streamline), \
            "dlssg_offered: " + streamline + " outside the Windows side"
    assert "dlss_why()" not in offered.replace("!linux_build && dev.device && dev.props.vendorID == 0x10DE && dlss_why() == DLSS_OK", ""), \
        "dlssg_offered: dlss_why() outside the Windows side"
    assert "dlss_checks::say_hidden_once(" in offered and "dlss_checks::hidden_by_smooth_motion(linux_build," in offered, \
        "dlssg_offered: the log line is not by the rule"
    assert "bool dlss_fg_available();" in (ROOT / "gpu" / "vk" / "vk_dlss.h").read_text(encoding="utf-8"), "vk_dlss.h: dlss_fg_available"
    assert "bool dlss_fg_available()" in dlss, "vk_dlss.cpp: dlss_fg_available"
    row = menu[menu.index("const char* hn_fg_method"):]
    row = row[:row.index("\n}\n")]
    assert "dlssg_note_wanted(variant)" in row and "dlss_checks::with_smooth_motion_note(" in row, "the row's hint: not by the rules"
    note = menu[menu.index("bool dlssg_note_wanted(int variant) {"):]
    assert note[:note.index("\n}\n")].count("dlss_checks::smooth_motion_note_wanted(") == 2, "dlssg_note_wanted: both builds go through the rule"
    # (no line the hint can have, with the sentence, is cut: the longest string in hn_framegen_fsr4 and hn_framegen, a "%s" at
    # most 20 characters, against the buffer's size)
    texts = menu[menu.index("const char* hn_framegen_fsr4(int variant)"):menu.index("const char* hn_fg_method")]
    literal = r'"(?:[^"\\]|\\.)*"'
    longest = 0
    for m in re.finditer(literal + r"(?:\s*" + literal + ")*", texts):
        joined = "".join(re.findall(literal, m.group(0)))
        longest = max(longest, len(re.sub(r"\\.", "x", joined[1:-1].replace('""', "")).replace("%s", "x" * 20)))
    assert longest > 150, "the longest hint text was not found (%d)" % longest
    size = int(re.search(r"static char with\[2\]\[(\d+)\]", row).group(1))
    note_len = len(re.search(r'kSmoothMotionNote = "([^"]*)"', (ROOT / "gpu" / "vk" / "dlss_checks.h").read_text(encoding="utf-8")).group(1))
    assert longest + note_len < size, "hn_fg_method: a buffer of %d cannot hold %d + %d and the NUL" % (size, longest, note_len)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    check_sources()
    with tempfile.TemporaryDirectory(prefix="dlss-checks-") as tmp:
        exe = Path(tmp) / "dlss-checks"
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", str(ROOT / "tests" / "test_dlss_checks.cpp"),
                        "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
