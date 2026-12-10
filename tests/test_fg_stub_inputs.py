"""(Triforce, 12-05) Frame generation's inputs at the stood-in network's same-size pass: on a card where the game's gameplay
upscale network does not translate (no cooperative matrices: an RX 580 and other GCN cards, older Intel; "program ... not
translated"), at Render resolution 100% (9dc98871eb7fc101, its input and output one size) AMD FSR 3.1's frame interpolation (and
NGX's frame generation on Linux) had no inputs at all and the renderer's own interpolation made every frame ("vk: fsr3fi: of the
last 600 presents 0 made by FSR 3.1, 600 without its inputs").

What was wrong, read from the source: the engine draws such a pass through vk_draw.cpp upscale_stub, which asks vk_fsr3.cpp
fsr3_upscale for frame generation's inputs (fi_inputs, since 11-24) but gave it every pass not known. fsr3_upscale takes a pass it
is not told is the gameplay upscale only when its output is larger than its input (the shape of the Render resolution's other
networks), so at the same-size pass it returned before fsr3_inputs::prepare. Where the network translates, fsr3_stand_in gives the
same pass known (gameplay_network) and the inputs are made there, with what moves by itself in their motion (b675ed6a0).

What must hold (no game, no GPU):
- stub_same_size.h fg_known(): known for frame generation's inputs alone (fi), at a pass as large as its input, the rule on;
  never for a pass that scales up, nor without fi (FSR 3.1 upscaling's passes, another program), nor with RX_VK_STUB_FG_INPUTS=0
  (compiled and run);
- upscale_stub reads the switch once, asks fg_known with its fi_inputs (frame generation alone, no FSR 3.1 upscaling, a gameplay
  network) and its areas after the size rule, ends the scene's pass before the inputs are recorded (for frame generation alone),
  gives fsr3_upscale fi_known (never a fixed false), and says once that they were made;
- fsr3_upscale (its own source, compiled with stand-ins and run): a same-size pass known, for frame generation alone, makes the
  inputs from the stub's input, notes the output, draws what moves by itself into their motion (own_drawn), draws nothing and
  returns false (the stub's picture follows as before); not known it makes nothing (the bug, and RX_VK_STUB_FG_INPUTS=0); a pass
  that scales up is taken not known as before; FSR 3.1 upscaling given a same-size pass not known refuses it as before; inputs
  made already this frame are not made again; inputs that cannot be made let the stored draws go;
- fsr3_stand_in still gives the gameplay networks known, and RX_VK_FORCE_UPSCALE_STUB=2 still sends them through the stub (the
  lab's way to take this path on a card where the network translates);
- the switch is in docs/development.md's table, with the lab switch.
Mutations of each of these fail. tests/test_upscale_fallback.py runs upscale_stub itself with these cases.

    python -I -B tests/test_fg_stub_inputs.py [--cxx clang++]
"""
import argparse
import os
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


def block(text, marker):
    start = text.index(marker)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


RULE = r"""
#include <cstdio>
#include "stub_same_size.h"
using namespace stub_same_size;
// (the rule as constants)
static_assert(fg_known(true, 2560u * 1440, 2560u * 1440, true), "the same-size pass, frame generation's inputs alone: known");
static_assert(!fg_known(true, 2560u * 1440, 2560u * 1440, false), "RX_VK_STUB_FG_INPUTS=0: not known, as before");
static_assert(!fg_known(false, 2560u * 1440, 2560u * 1440, true), "no frame generation's inputs alone (FSR 3.1 upscaling's): not known");
static_assert(!fg_known(true, 2560u * 1440, 1920u * 1080, true), "a pass that scales up: not known, as before (taken all the same)");
static_assert(!fg_known(true, 1280u * 720, 2560u * 1440, true), "a smaller output: never");
static_assert(!fg_known(true, 0, 0, true), "nothing written: never");
int main() {
    const bool ok = on(nullptr) && on("1") && on("2") && !on("0");
    std::puts(ok ? "PASS: fg_known" : "FAIL: RX_VK_STUB_FG_INPUTS is not on unless 0");
    return ok ? 0 : 1;
}
"""

# fsr3_upscale's own source with stand-ins for what it calls: what the stub's call makes of a pass
PREFIX = r"""
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
using VkCommandBuffer = uintptr_t;
using VkImageView = uintptr_t;
using VkSampler = uintptr_t;
using VkPipeline = uintptr_t;
using VkPipelineLayout = uintptr_t;
using VkFormat = uint32_t;
constexpr uintptr_t VK_NULL_HANDLE = 0;
constexpr VkFormat VK_FORMAT_B10G11R11_UFLOAT_PACK32 = 122, VK_FORMAT_R16G16B16A16_SFLOAT = 97;
constexpr uint32_t VK_IMAGE_LAYOUT_GENERAL = 1, VK_PIPELINE_BIND_POINT_COMPUTE = 1, VK_SHADER_STAGE_COMPUTE_BIT = 32;
enum VkStructureType { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET = 35 };
enum VkDescriptorType { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER = 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE = 3 };
struct VkDescriptorImageInfo { VkSampler sampler; VkImageView imageView; uint32_t imageLayout; };
struct VkWriteDescriptorSet {
    VkStructureType sType;
    const void* pNext = nullptr;
    uint32_t dstBinding = 0, descriptorCount = 0;
    VkDescriptorType descriptorType{};
    const VkDescriptorImageInfo* pImageInfo = nullptr;
};
struct Texture { VkFormat format = VK_FORMAT_B10G11R11_UFLOAT_PACK32; uint32_t width = 0, height = 0; };

// (what a case sets, and what the stand-ins saw)
bool upscaling_on = false, fg_motion = true, made_before = false, prepare_ok = true;
uint32_t cam_w = 0, cam_h = 0, noted_w = 0, noted_h = 0;
unsigned prepares = 0, motion_asks = 0, motion_with_frame = 0, pre_dispatches = 0, upscales = 0, dispatches = 0, own_lines = 0;
int own_drawn_n = -1;
const Texture* prepared_from = nullptr;
VkImageView prepared_view = 0;

bool fsr3_wanted() { return upscaling_on; }
bool temporal_scene_format(VkFormat f) { return f == VK_FORMAT_B10G11R11_UFLOAT_PACK32; }
bool temporal_fg_motion() { return fg_motion; }
bool temporal_pre_dispatch(VkCommandBuffer, Texture*, VkImageView, Texture*, VkImageView, uint32_t, bool) {
    pre_dispatches++;
    return false;
}
namespace fsr3_math {
struct Camera {};
inline uint32_t jitter_phases(uint32_t, uint32_t) { return 8; }
}
namespace fsr3_inputs {
struct Frame {
    VkImageView color = 0, depth = 0, motion = 0;
    uint32_t width = 0, height = 0;
    float jitter[2]{};
    fsr3_math::Camera camera;
    bool reset = false;
    float frame_ms = 16.667f;
    uint64_t frame = 0;
};
bool wanted() { return true; }
void note_output(uint32_t w, uint32_t h) { noted_w = w, noted_h = h; }
bool is_scene(const Texture* in) { return in && cam_w && in->width == cam_w && in->height == cam_h; }
bool made_this_frame() { return made_before; }
bool prepare(VkCommandBuffer, Texture* in, VkImageView v, Frame& f, bool linear) {
    prepares++, prepared_from = in, prepared_view = v;
    assert(!linear);   // (the B10G11R11 scene: no RGBA16F colour)
    if (!prepare_ok || !cam_w || in->width != cam_w || in->height != cam_h) return false;   // (it says why itself)
    f.width = in->width, f.height = in->height, f.frame = 5;
    return true;
}
void own_drawn(int n) { own_drawn_n = n; }
uint32_t jitter_size(int) { return 0; }
void upscaled(uint32_t, uint32_t, uint32_t, uint32_t) {}
}
int temporal_fsr3_motion(VkCommandBuffer, const fsr3_inputs::Frame* f) {
    motion_asks++, motion_with_frame += f != nullptr;
    return f ? 12 : 0;
}
namespace fsr3 {
struct Inputs {
    VkImageView color = 0, depth = 0, motion = 0, reactive = 0;
    uint32_t render_width = 0, render_height = 0, upscale_width = 0, upscale_height = 0;
    float jitter[2]{};
    uint32_t jitter_phases = 8;
    bool dynamic = false;
    fsr3_math::Camera camera;
    float frame_time_ms = 16.667f;
    bool reset = false;
    float sharpness = 0.0f;
};
bool upscale(VkCommandBuffer, const Inputs&) { upscales++; return true; }
VkImageView output_view() { return 77; }
uintptr_t output_image() { return 0; }   /* ((Triforce) DLSS 5 over FSR's picture: off here */
}
bool dlss_nr_active() { return false; }
VkImageView temporal_nr_over(VkCommandBuffer, const fsr3_inputs::Frame&, uintptr_t, VkImageView v, uint32_t, uint32_t) { return v; }
namespace reactive {
struct Mask { VkImageView view = 0; };
bool mask(VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t, VkImageView, Mask&) { return false; }
}
struct Out {
    std::mutex mu;
    uint64_t drawn = 0;
    const char* reason = nullptr;
    bool told_first = false;
    VkSampler point = 0;
    VkPipeline pipe = 0, pipe_hdr = 0;
    VkPipelineLayout layout = 0;
};
Out& out_state() { static Out o; return o; }
void own_noted(Out&, int, uint64_t) {}
std::string own_said(Out&) { return std::string(); }
bool fail(const char*, bool = true) { return false; }
bool make_out_pipeline(bool) { return true; }
void descriptors_disturbed() {}
bool resolution_auto() { return false; }
bool fsr3_native() { return false; }
float own_sharpness(uint32_t, uint32_t) { return 0.0f; }
void upscale_lod_note(uint32_t, uint32_t, uint32_t) {}
void full_barrier(VkCommandBuffer) {}
void logf(const char* format, ...) {
    if (std::strstr(format, "has what moves by itself in its motion with ")) own_lines++;
}
void vkCmdBindPipeline(VkCommandBuffer, uint32_t, VkPipeline) {}
void vkCmdPushDescriptorSetKHR(VkCommandBuffer, uint32_t, VkPipelineLayout, uint32_t, uint32_t, const VkWriteDescriptorSet*) {}
void vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout, uint32_t, uint32_t, uint32_t, const void*) {}
void vkCmdDispatch(VkCommandBuffer, uint32_t, uint32_t, uint32_t) { dispatches++; }
"""

SUFFIX = r"""
int main(int argc, char** argv) {
    assert(argc == 2);
    const std::string mode = argv[1];
    Texture in, out;
    in.width = 2560, in.height = 1440, out.width = 2560, out.height = 1440;   // (Render resolution 100%: one size)
    cam_w = 2560, cam_h = 1440;   // (this frame's scene)
    bool known = true;
    if (mode == "fg-same-unknown") known = false;   // (the stub's call before, and with RX_VK_STUB_FG_INPUTS=0)
    if (mode == "fg-up-unknown") in.width = 1920, in.height = 1080, cam_w = 1920, cam_h = 1080, known = false;   // (75%: 11-24's)
    if (mode == "fsr3-same-unknown") upscaling_on = true, known = false;   // (FSR 3.1 upscaling: the stub's call, as before)
    if (mode == "fg-same-known-noscene") cam_w = cam_h = 0;
    if (mode == "fg-same-known-made") made_before = true;
    const bool drew = fsr3_upscale((VkCommandBuffer)5, 0x9dc98871eb7fc101ull, known, &in, (VkImageView)101, &out, (VkImageView)102, 0);
    assert(!drew && upscales == 0 && dispatches == 0);   // (frame generation alone, or a refused pass: nothing drawn)
    if (mode == "fg-same-known") {
        // (the fix: made from the stub's input, the output noted, what moves by itself drawn into the motion and counted)
        assert(prepares == 1 && prepared_from == &in && prepared_view == (VkImageView)101);
        assert(noted_w == 2560 && noted_h == 1440 && motion_asks == 1 && motion_with_frame == 1 && own_drawn_n == 12 && own_lines == 1);
        assert(pre_dispatches == 0);
    } else if (mode == "fg-same-unknown") {
        // (the bug: refused before the inputs, nothing noted, the draws never taken)
        assert(prepares == 0 && noted_w == 0 && motion_asks == 0 && own_drawn_n == -1);
    } else if (mode == "fg-up-unknown") {
        assert(prepares == 1 && noted_w == 2560 && noted_h == 1440 && motion_with_frame == 1 && own_drawn_n == 12);
    } else if (mode == "fsr3-same-unknown") {
        // (FSR 3.1 upscaling given the same-size pass not known: refused there, as before; its before-the-bloom answer asked once)
        assert(prepares == 0 && noted_w == 0 && motion_asks == 0 && pre_dispatches == 1);
    } else if (mode == "fg-same-known-noscene") {
        // (no scene this frame: prepare says why; the stored draws let go, nothing counted)
        assert(prepares == 1 && motion_asks == 1 && motion_with_frame == 0 && own_drawn_n == -1);
    } else if (mode == "fg-same-known-made") {
        // (made already this frame by the upscaler chain: not again)
        assert(prepares == 0 && motion_asks == 0);
    } else {
        assert(!"no such case");
    }
    std::printf("PASS: %s\n", mode.c_str());
    return 0;
}
"""

CASES = ("fg-same-known", "fg-same-unknown", "fg-up-unknown", "fsr3-same-unknown", "fg-same-known-noscene", "fg-same-known-made")


def checks(t):
    draw, fsr3, rule, dev = t["draw"], t["fsr3"], t["rule"], t["dev"]
    check("constexpr bool fg_known(bool fi, uint64_t out_area, uint64_t in_area, bool on) {\n"
          "    return on && fi && out_area == in_area && out_area != 0;\n}" in rule,
          "stub_same_size.h has no fg_known rule (frame generation alone, the same-size pass, the switch on)")
    stub = function(draw, "bool upscale_stub(VkCommandBuffer cmd, const NvnState& s, uint64_t key) {")
    fi = "const bool fi_inputs = !fsr3_wanted() && (fsr3fi::frames_wanted() || framegen_ngx_makes()) && gameplay;"
    check(fi in stub, "upscale_stub's fi_inputs is no longer frame generation alone (no FSR 3.1 upscaling) at a gameplay network")
    read = 'static const bool fg_inputs_on = stub_same_size::on(getenv("RX_VK_STUB_FG_INPUTS"));'
    check(read in stub, "upscale_stub does not read RX_VK_STUB_FG_INPUTS once through stub_same_size::on")
    ask = "const bool fi_known = stub_same_size::fg_known(fi_inputs, out_area, in_area, fg_inputs_on);"
    check(ask in stub, "upscale_stub does not ask fg_known with fi_inputs, its areas and the switch")
    call = "fsr3_upscale(cmd, key, fi_known, src, in_view, dst, out_view, 0)"
    check(call in stub and stub.count("fsr3_upscale(") == 1, "upscale_stub does not give fsr3_upscale fi_known (the same-size pass "
          "is not known there: frame generation's inputs are never made at Render resolution 100%)")
    check(stub.index("if (!stub_same_size::sized(out_area, in_area, gameplay, same_size))") < stub.index(ask) < stub.index(call),
          "fg_known is asked before the size rule or after the call")
    end = "        if (fi_inputs) end_pass(cmd);\n"
    check(end in stub and stub.index("ParLock lk;") < stub.index(end) < stub.index(call),
          "the scene's pass is not ended (outside the lock) before frame generation's inputs are recorded")
    said = stub[stub.index("        if (fi_known) {"):]
    said = said[:said.index("\n        }\n")]
    check(stub.index(call) < stub.index("        if (fi_known) {") and "fsr3_inputs::made_this_frame()" in said and "told_fi.exchange(true" in said and
          "frame generation's inputs made at network %016llx's pass as large as its input" in said,
          "upscale_stub does not say once that the inputs were made at the same-size pass")
    check(stub.count("stub_picture_written(cmd, stub_hud_picture, stub_fx_picture);") == 3,
          "upscale_stub's pictures (and their HUD copies) are not drawn as before")
    # the stand-in where the network runs: the same pass known (what the stub now matches); the lab's way onto this path
    check("fsr3_upscale(cmd, p.key, gameplay_network(p.key), in," in function(draw, "bool fsr3_stand_in("),
          "fsr3_stand_in no longer gives the gameplay networks known")
    dispatch = function(draw, "void dispatch(VkCommandBuffer cmd, NvnState& s, uint32_t x, uint32_t y, uint32_t z, uint64_t indirect) {")
    check("(force_stub >= 2 || !gameplay_network(cp->key))" in dispatch and
          "if ((!cp || cp->failed || slow_network) && upscale_stub(cmd, s, compute_code_key(s)))" in dispatch,
          "RX_VK_FORCE_UPSCALE_STUB=2 no longer sends the gameplay networks through the stub (the lab's repro on an RTX)")
    # fsr3_upscale: the rule for a pass not known is the shape of an upscale (the same size refused), and for frame generation
    # alone it makes the inputs and draws nothing
    up = function(fsr3, "bool fsr3_upscale(VkCommandBuffer cmd, uint64_t key, bool known, Texture* in, VkImageView in_view, Texture* out,")
    gate = up[up.index("if (!known && ("):]
    check("(out->width >> out_level) <= in->width || !fsr3_inputs::is_scene(in)))\n        return false;" in gate[:400],
          "fsr3_upscale's rule for a pass not known changed: the Render resolution's other networks are no longer taken by shape")
    alone = up[up.index("if (!upscaling) {   // (frame interpolation's inputs alone"):]
    check(up.index("if (!fsr3_inputs::prepare(cmd, in, in_view, f, hdr)) {") < up.index("if (!upscaling) {   // (frame interpolation") and
          alone[:alone.index("\n    }\n")].rstrip().endswith("return false;"),
          "fsr3_upscale no longer makes the inputs and returns false (draws nothing) for frame generation alone")
    check("| `RX_VK_STUB_FG_INPUTS=0` |" in dev and "`RX_VK_FORCE_UPSCALE_STUB=2`" in dev[dev.index("| `RX_VK_STUB_FG_INPUTS=0` |"):][:3000],
          "docs/development.md: no RX_VK_STUB_FG_INPUTS=0 row naming the lab's RX_VK_FORCE_UPSCALE_STUB=2")


MUTATIONS = [
    ("the stub's old call (not known)", "draw", "fsr3_upscale(cmd, key, fi_known, src, in_view, dst, out_view, 0)",
     "fsr3_upscale(cmd, key, false, src, in_view, dst, out_view, 0)"),
    ("known for FSR 3.1 upscaling too", "draw",
     "const bool fi_inputs = !fsr3_wanted() && (fsr3fi::frames_wanted() || framegen_ngx_makes()) && gameplay;",
     "const bool fi_inputs = (fsr3fi::frames_wanted() || framegen_ngx_makes()) && gameplay;"),
    ("every pass known", "rule", "    return on && fi && out_area == in_area && out_area != 0;", "    return on && fi;"),
    ("the switch ignored", "rule", "    return on && fi && out_area == in_area", "    return fi && out_area == in_area"),
    ("the switch not read", "draw", 'stub_same_size::on(getenv("RX_VK_STUB_FG_INPUTS"))', "true"),
    ("the pass not ended", "draw", "        if (fi_inputs) end_pass(cmd);\n", ""),
    ("the once line said without the inputs", "draw", "fsr3_inputs::made_this_frame() &&", ""),
    ("the stand-in's pass not known", "draw", "fsr3_upscale(cmd, p.key, gameplay_network(p.key), in,", "fsr3_upscale(cmd, p.key, false, in,"),
    ("the lab switch lost", "draw", "(force_stub >= 2 || !gameplay_network(cp->key))", "!gameplay_network(cp->key)"),
    ("the not-known rule takes the same size", "fsr3", "(out->width >> out_level) <= in->width || !fsr3_inputs::is_scene(in)))",
     "(out->width >> out_level) < in->width || !fsr3_inputs::is_scene(in)))"),
    ("the row lost", "dev", "| `RX_VK_STUB_FG_INPUTS=0` |", "| `RX_VK_STUB_FG_INPUTS` |"),
]


def compile_and_run(cxx, tmp, name, text, args_list):
    c, exe = Path(tmp) / (name + ".cpp"), Path(tmp) / (name + (".exe" if os.name == "nt" else ""))
    c.write_text(text, encoding="utf-8")
    subprocess.run([cxx, "-std=c++20", "-O1", "-UNDEBUG", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-unused-variable",
                    "-Wno-unused-function", "-I" + str(VK), str(c), "-o", str(exe)], check=True)
    env = {k: v for k, v in os.environ.items() if k not in ("RX_VK_FG_OWN_MOTION", "RX_VK_STUB_FG_INPUTS")}
    for args in args_list:
        r = subprocess.run([str(exe)] + args, capture_output=True, text=True, env=env)
        check(r.returncode == 0, "%s %s:\n%s%s" % (name, " ".join(args), r.stdout, r.stderr))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="clang++")
    args = parser.parse_args()
    texts = {"draw": (VK / "vk_draw.cpp").read_text(encoding="utf-8"),
             "fsr3": (VK / "vk_fsr3.cpp").read_text(encoding="utf-8"),
             "rule": (VK / "stub_same_size.h").read_text(encoding="utf-8"),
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
    body = block(texts["fsr3"], "bool fsr3_upscale(VkCommandBuffer cmd, uint64_t key, bool known,")
    with tempfile.TemporaryDirectory(prefix="fg-stub-inputs-") as tmp:
        compile_and_run(args.cxx, tmp, "rule", RULE, [[]])
        compile_and_run(args.cxx, tmp, "upscale", PREFIX + body + SUFFIX, [[c] for c in CASES])
    print("PASS: frame generation's inputs are made at the stood-in network's same-size pass (RX_VK_STUB_FG_INPUTS=0: not, as "
          "before); FSR 3.1 upscaling's passes as before; the old lines fail")


if __name__ == "__main__":
    main()
