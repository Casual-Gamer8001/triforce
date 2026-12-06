"""(Triforce, 12-05) RX_VK_FSR_FG_PICK: which of its two colours a pixel of AMD FSR 3.1's made frames takes, the game's motion's or
the optical flow's (a lab switch for the owner's shadows that flicker in the made frames on Death Mountain Trail).

What must hold (no game, no GPU; tests/test_fsr3_shaders.py recompiles the headers and compares them, on Linux):
- scripts/fsr3_shaders.py's FI_PATCHES applied to the vendored headers (patched_fi_headers, run here) give the interpolation a
  TriforcePick() of dispatchFlags bits 18 and 19, and computeInterpolatedColor sets fGameMvBias to 1 (1: the game's) or 0 (2:
  the optical flow's) after AMD's own bias and its first-frames rule and before the bias is used;
- vk_fsr3fi.cpp puts the same bits there (kPickShift 18) from RX_VK_FSR_FG_PICK, read once, in every mode (HUD-less too), and
  0 unless the switch says game, 1, flow or 2;
- the switch is in docs/development.md's table.
Mutations of each of these fail.

    python -I -B tests/test_fsr3fi_pick.py
"""
import importlib.util
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"

spec = importlib.util.spec_from_file_location("fsr3_shaders_under_test", ROOT / "scripts" / "fsr3_shaders.py")
fsr3_shaders = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fsr3_shaders)


def check(ok, why):
    if not ok:
        raise SystemExit("FAIL: " + why)


def function(source, head):
    start = source.index(head)
    return source[start:source.index("\n}\n", start) + 3]


def checks(t):
    fi, cb, cpp, dev = t["fi"], t["cb"], t["cpp"], t["dev"]
    check("    FfxUInt32 TriforcePick()\n    {\n        return (cbFI.dispatchFlags >> 18) & 3u;\n    }\n" in cb,
          "the patched callbacks have no TriforcePick of dispatchFlags bits 18 and 19")
    color = function(fi, "void computeInterpolatedColor(")
    own = "        fGameMvBias = ffxLerp(fGameMvBias, 1.0f, fFrameIndexFactor);\n"
    game = "        if (TriforcePick() == 1u) fGameMvBias = 1.0f;\n"
    flow = "        else if (TriforcePick() == 2u) fGameMvBias = 0.0f;\n"
    used = "        fInterpolatedColor = ffxLerp(ofColor, fInterpolatedColor, ffxSaturate(fGameMvBias));\n"
    check(own in color and game in color and flow in color and used in color, "computeInterpolatedColor lacks the pick")
    check(color.index(own) < color.index(game) < color.index(flow) < color.index(used),
          "the pick is not after AMD's bias and its first-frames rule, or not before the bias is used")
    check("constexpr uint32_t kPickShift = 18;" in cpp, "vk_fsr3fi.cpp's kPickShift is not bit 18")
    pick = function(cpp, "uint32_t pick_flags() {")
    check('getenv("RX_VK_FSR_FG_PICK")' in pick and "static const uint32_t flags = []() -> uint32_t {" in pick,
          "pick_flags does not read RX_VK_FSR_FG_PICK once")
    check('(!strcmp(e, "game") || !strcmp(e, "1")) ? 1u' in pick and '(!strcmp(e, "flow") || !strcmp(e, "2")) ? 2u : 0u' in pick
          and "!e || !*e ? 0u" in pick, "pick_flags does not give 1 for game, 2 for flow, 0 otherwise")
    check("return v << kPickShift;" in pick, "pick_flags does not put the value at kPickShift")
    check("k.dispatch_flags = (hudless ? 0u : keep_static_flag() | (keep_static_flag() && in.hud_mask ? kHudMask : 0u)) | pick_flags();"
          in cpp, "the dispatch flags do not carry the pick in every mode")
    check("| `RX_VK_FSR_FG_PICK=game`, `=flow` |" in dev, "docs/development.md: RX_VK_FSR_FG_PICK is not in the switches table")


MUTATIONS = [
    ("no helper", "cb", "        return (cbFI.dispatchFlags >> 18) & 3u;\n", "        return (cbFI.dispatchFlags >> 16) & 3u;\n"),
    ("the pick before AMD's first-frames rule", "fi",
     "        fGameMvBias = ffxLerp(fGameMvBias, 1.0f, fFrameIndexFactor);\n"
     "        // (Triforce) RX_VK_FSR_FG_PICK: the game's motion's colour alone (1), or the optical flow's alone (2)\n"
     "        if (TriforcePick() == 1u) fGameMvBias = 1.0f;\n"
     "        else if (TriforcePick() == 2u) fGameMvBias = 0.0f;\n",
     "        // (Triforce) RX_VK_FSR_FG_PICK: the game's motion's colour alone (1), or the optical flow's alone (2)\n"
     "        if (TriforcePick() == 1u) fGameMvBias = 1.0f;\n"
     "        else if (TriforcePick() == 2u) fGameMvBias = 0.0f;\n"
     "        fGameMvBias = ffxLerp(fGameMvBias, 1.0f, fFrameIndexFactor);\n"),
    ("flow as game", "fi", "        else if (TriforcePick() == 2u) fGameMvBias = 0.0f;\n", "        else if (TriforcePick() == 2u) fGameMvBias = 1.0f;\n"),
    ("another bit", "cpp", "constexpr uint32_t kPickShift = 18;", "constexpr uint32_t kPickShift = 16;"),
    ("not in HUD-less mode", "cpp", "(hudless ? 0u : keep_static_flag() | (keep_static_flag() && in.hud_mask ? kHudMask : 0u)) | pick_flags();",
     "hudless ? 0u : keep_static_flag() | (keep_static_flag() && in.hud_mask ? kHudMask : 0u) | pick_flags();"),
    ("on by default", "cpp", "!e || !*e ? 0u", "!e || !*e ? 1u"),
    ("not in the table", "dev", "| `RX_VK_FSR_FG_PICK=game`, `=flow` |", "| `RX_VK_FSR_FG_PICK` |"),
]


def main():
    with tempfile.TemporaryDirectory(prefix="fsr3fi-pick-") as tmp:
        headers = fsr3_shaders.patched_fi_headers(tmp)
        texts = {"fi": (headers / "ffx_frameinterpolation.h").read_text(encoding="utf-8"),
                 "cb": (headers / "ffx_frameinterpolation_callbacks_glsl.h").read_text(encoding="utf-8"),
                 "cpp": (VK / "vk_fsr3fi.cpp").read_text(encoding="utf-8"),
                 "dev": (ROOT / "docs" / "development.md").read_text(encoding="utf-8")}
    checks(texts)
    for name, which, new, old in MUTATIONS:
        check(new in texts[which], "the mutation '%s' has nothing to change" % name)
        t = dict(texts)
        t[which] = t[which].replace(new, old, 1)
        try:
            checks(t)
        except SystemExit:
            continue
        raise SystemExit("FAIL: the mutation '%s' passed" % name)
    print("PASS: RX_VK_FSR_FG_PICK picks the game's motion's or the optical flow's colour in FSR 3.1's made frames, AMD's choice "
          "unless set; the old lines fail")


if __name__ == "__main__":
    main()
