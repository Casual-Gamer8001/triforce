"""(Triforce, 12-05) Frame generation's motion has what moves by itself in it with the game's own upscale too: the owner's smear
of Link and everyone in AMD FSR 3.1's made frames at full size (2560x1440 from 2560x1440, no upscaler, FSR 3.1 at 2x; the log's
600-present line "0 with the upscaler chain's motion", and "AMD FSR 3.1's frame interpolation has what moves by itself in its
motion" never said).

What was wrong, read from the source: with no engine of the chain and no FSR 3.1 upscaling, fsr3_upscale makes frame
generation's inputs at the gameplay network's dispatch (9dc98871eb7fc101 at Render resolution 100%) and asks the chain's redraws
for them (temporal_fg_motion, since 11-24), but a draw stores its positions (vk_draw.cpp push_capture) or is taken as skinned
(skin_check) only at a scene size, temporal_scene_size, which knew the chain's noted output (never noted with no engine:
temporal_upscale returns at once) or FSR 3.1 upscaling's. So no draw of the scene stored anything and the redraws had nothing
to draw, at any Render resolution.

What must hold (no game, no GPU):
- fg_motion.h native(): on unless RX_VK_FG_NATIVE_OWN_MOTION=0 or RX_VK_FG_OWN_MOTION=0 (compiled and run);
- temporal_scene_size takes FSR's inputs' scene size while frame generation that takes these inputs is asked with the game's own
  upscale (temporal_fg_motion) and the switch is on, the FSR 3.1 upscaling rule kept; the switch read once through native(), said
  once, and only asked once the rest holds (the line is not said in a run without such frame generation);
- temporal_fg_motion is still the game's own upscale with FSR 3.1's interpolation or NGX, so the stores cost nothing otherwise;
- fsr3_upscale notes the redraws' count in the frame (own_drawn) after it asked for them, and its once line says the sizes;
- own_drawn sets the count on this frame's inputs alone, under their lock; the Frame carries it;
- the FSR 3.1 interpolation's and NGX's 600-present lines count it;
- the switch is in docs/development.md's table.
Mutations of each of these fail.

    python -I -B tests/test_fg_native_motion.py [--cxx clang++]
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


def function(source, head):
    start = source.index(head)
    return source[start:source.index("\n}\n", start) + 3]


PROGRAM = r"""
#include <cstdio>
#include "fg_motion.h"
static int fails = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL:%d %s\n", __LINE__, #x); fails++; } } while (0)
using namespace fg_motion;
int main() {
    // (on by default, and with either switch set to anything but 0)
    CHECK(native(nullptr, nullptr) && native("", "") && native("1", nullptr) && native(nullptr, "1") && native("2", "1"));
    // (RX_VK_FG_NATIVE_OWN_MOTION=0: the camera's alone, as before)
    CHECK(!native("0", nullptr) && !native("0", "1"));
    // (RX_VK_FG_OWN_MOTION=0, the camera's alone for every generator: no stores for nothing)
    CHECK(!native(nullptr, "0") && !native("1", "0") && !native("0", "0"));
    return fails ? 1 : 0;
}
"""


def checks(t):
    temporal, fsr3, inputs, inputs_h, framegen, motion_h, dev = (t["temporal"], t["fsr3"], t["inputs"], t["inputs_h"], t["framegen"],
                                                                 t["motion_h"], t["dev"])
    check("inline bool native(const char* native_own, const char* fg_own) { return !camera_alone(native_own) && !camera_alone(fg_own); }"
          in motion_h, "fg_motion.h has no native() rule (either switch at 0: the camera's alone)")
    size = function(temporal, "bool temporal_scene_size(uint32_t width, uint32_t height) {")
    check("(fsr3_wanted() && fsr3_inputs::scene_size(width, height))" in size, "temporal_scene_size lost FSR 3.1 upscaling's scene")
    clause = "(fsr3_inputs::scene_size(width, height) && temporal_fg_motion() && fg_native_own_switch())"
    check(clause in size, "temporal_scene_size knows no scene with the game's own upscale while FSR 3.1's interpolation or NGX is "
          "asked: no draw stores its positions there, and frame generation has the camera's motion alone")
    check(size.index("temporal_fg_motion()") < size.index("fg_native_own_switch()"),
          "the switch is asked (and said) before frame generation is known to be asked with the game's own upscale")
    switch = function(temporal, "bool fg_native_own_switch() {")
    check('fg_motion::native(native_own, getenv("RX_VK_FG_OWN_MOTION"))' in switch and 'getenv("RX_VK_FG_NATIVE_OWN_MOTION")' in switch,
          "the switch is not read through fg_motion::native with RX_VK_FG_NATIVE_OWN_MOTION and RX_VK_FG_OWN_MOTION")
    check("static const bool on = [] {" in switch and "logf(\"vk: frame generation's motion with the game's own upscale: %s\"" in switch,
          "the switch is not read once and said once")
    fgm = function(temporal, "bool temporal_fg_motion() {")
    check("    return temporal_mode() == ur::GAME && !fsr3_wanted() &&\n"
          "           (fsr3fi::frames_wanted() != 0 || framegen_ngx_makes() || fsr4fg::frames_wanted());\n}" in fgm,
          "temporal_fg_motion is no longer the game's own upscale with FSR 3.1's interpolation, NGX or FSR 4's frame generation")
    up = function(fsr3, "bool fsr3_upscale(VkCommandBuffer cmd, uint64_t key, bool known, Texture* in, VkImageView in_view, Texture* out,")
    ask = "const int own = temporal_fsr3_motion(cmd, camera_only ? nullptr : &f);"
    check(ask in up and "fsr3_inputs::own_drawn(own);" in up and up.index(ask) < up.index("fsr3_inputs::own_drawn(own);"),
          "fsr3_upscale does not note the redraws' count after asking for them")
    check("has what moves by itself in its motion with " in up and "the scene %ux%u, " in up,
          "fsr3_upscale's once line lost its words or the sizes")
    drawn = function(inputs, "void own_drawn(int draws) {")
    check("std::lock_guard lk(s.mu);" in drawn and "s.have_frame && s.frame.frame == texture_frame_no()" in drawn and
          "s.frame.own_draws = std::max(0, draws);" in drawn, "own_drawn does not set this frame's count under the inputs' lock")
    check("int own_draws = 0;" in inputs_h and "void own_drawn(int draws);" in inputs_h, "vk_fsr3_inputs.h lacks own_draws or own_drawn")
    fi = function(framegen, "int fsr3fi_frames(")
    check("own_native += f.own_draws > 0" in fi and "with what moves by itself drawn in at the game's own upscale" in fi,
          "FSR 3.1's interpolation's 600-present line does not count the frames with what moves by itself drawn in")
    check(fi.index("fsr3_inputs::take(f)") < fi.index("own_native += f.own_draws > 0"), "the count is read before the inputs are taken")
    ngx = function(framegen, "int ngx_fg_frames(")
    check("own_native += f.own_draws > 0;" in ngx and "moves by itself drawn in at the game's own upscale" in ngx,
          "NGX's 600-present line does not count the frames with what moves by itself drawn in")
    check("| `RX_VK_FG_NATIVE_OWN_MOTION=0` |" in dev, "docs/development.md: RX_VK_FG_NATIVE_OWN_MOTION=0 is not in the switches table")


MUTATIONS = [
    ("the old scene size (the owner's smear)", "temporal",
     " ||\n           (fsr3_inputs::scene_size(width, height) && temporal_fg_motion() && fg_native_own_switch());", ";"),
    ("the switch asked first", "temporal", "(fsr3_inputs::scene_size(width, height) && temporal_fg_motion() && fg_native_own_switch())",
     "(fsr3_inputs::scene_size(width, height) && fg_native_own_switch() && temporal_fg_motion())"),
    ("the switch without RX_VK_FG_OWN_MOTION", "temporal", 'fg_motion::native(native_own, getenv("RX_VK_FG_OWN_MOTION"))',
     "fg_motion::native(native_own, nullptr)"),
    ("the rule on whatever the switches", "motion_h", "return !camera_alone(native_own) && !camera_alone(fg_own); }", "return true; }"),
    ("the stores for any upscale", "temporal",
     "    return temporal_mode() == ur::GAME && !fsr3_wanted() &&\n",
     "    return !fsr3_wanted() &&\n"),
    ("the count not noted", "fsr3", "            fsr3_inputs::own_drawn(own);", ""),
    ("the count on another frame", "inputs", "if (s.have_frame && s.frame.frame == texture_frame_no()) s.frame.own_draws",
     "if (s.have_frame) s.frame.own_draws"),
    ("the count not read", "framegen", "    own_native += f.own_draws > 0, own_native_draws", "    own_native_draws"),
    ("NGX's count not read", "framegen", "    own_native += f.own_draws > 0;\n", ""),
    ("the switch not in the table", "dev", "| `RX_VK_FG_NATIVE_OWN_MOTION=0` |", "| `RX_VK_FG_NATIVE_OWN_MOTION` |"),
]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="clang++")
    args = parser.parse_args()
    texts = {"temporal": (VK / "vk_temporal.cpp").read_text(encoding="utf-8"),
             "fsr3": (VK / "vk_fsr3.cpp").read_text(encoding="utf-8"),
             "inputs": (VK / "vk_fsr3_inputs.cpp").read_text(encoding="utf-8"),
             "inputs_h": (VK / "vk_fsr3_inputs.h").read_text(encoding="utf-8"),
             "framegen": (VK / "vk_framegen.cpp").read_text(encoding="utf-8"),
             "motion_h": (VK / "fg_motion.h").read_text(encoding="utf-8"),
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

    with tempfile.TemporaryDirectory(prefix="fg-native-") as tmp:
        c, exe = Path(tmp) / "native.cpp", Path(tmp) / "native.exe"
        c.write_text(PROGRAM, encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-I" + str(VK), str(c), "-o", str(exe)], check=True)
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        check(r.returncode == 0, "the rule as made:\n" + r.stdout)
    print("PASS: frame generation's motion has what moves by itself in it with the game's own upscale (RX_VK_FG_NATIVE_OWN_MOTION=0: "
          "the camera's alone); the old lines fail")


if __name__ == "__main__":
    main()
