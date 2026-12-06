"""Depth and stencil targets in their optimal layouts, and a pass's depth clear by its load (gpu/vk/depth_layouts.h,
vk_texture.cpp, vk_draw.cpp, vk_xfer.cpp; docs/depth-layouts.md). No game, no GPU.

The rule: a depth or stencil image is in DEPTH_STENCIL_ATTACHMENT_OPTIMAL ("home") at both ends of every command buffer, between
render passes and after every operation on it; a draw pass holds its depth target read-only, or GENERAL where a draw samples the
target it writes, and the depth textures its draws sample read-only, until end_pass; a transfer, clear, readback, dump or
sampling pass holds it for its own length (DepthLayoutScope). So no layout is kept with a texture across command buffers, which
the parallel replay's segments, the uploads' own command buffers and the recorder thread record in any order.
RX_VK_DEPTH_LAYOUTS=0: everything in GENERAL and every depth clear made as before.

Checked here, each piece cut out of the source and run with stand-ins:
 1. depth_layouts.h's rules (switch, home and read layouts, the attachment's layout, the store, the barrier, whole-image
    clears, the clear by the pass's load, the pushed descriptors' view word);
 2. create(): a depth image made UNDEFINED -> TRANSFER_DST_OPTIMAL -> cleared -> DEPTH_STENCIL_ATTACHMENT_OPTIMAL, a colour one
    in GENERAL as before, and every one in GENERAL with the switch off;
 3. vk_texture.cpp's DepthLayoutScope and the holds (depth_hold, depth_held, depth_holds_release): each change from where the
    image is on its command buffer and back, nothing for a colour texture or with the switch off, discard as oldLayout UNDEFINED,
    each command buffer's own;
 4. vk_draw.cpp's begin_pass, end_pass's pass_unhold and clear_depth_stencil run against a model of the layouts a command buffer
    puts its images in (each barrier's oldLayout the image's layout there, each attachment in the layout its image is in, every
    image home at the command buffer's end), on and off;
 5. the pushed descriptors' words see a layout change (words_append, words_same_store);
 6. vk_xfer.cpp's copy_b2t, copy_t2t and clear_tex against the same model;
 7. every other place reads as docs/depth-layouts.md says (descriptors, draw(), dispatch(), the recordings' ends, the uploads,
    the compaction, the dump, the upscalers' inputs, ReShade, Evil HD's ambient occlusion, the mesh fallback, a part's split).

python -I -B tests/test_target_layouts.py --cxx clang++ --headers <Vulkan-Headers/include>
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves tests/ off sys.path)
from srccut import block, between   # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{vulkan_headers}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"


def read(name):
    return (VK / name).read_text(encoding="utf-8")


def build_and_run(cxx, headers, name, code, tmp):
    cpp = tmp / f"{name}.cpp"
    exe = tmp / (f"{name}.exe" if os.name == "nt" else name)
    cpp.write_text(code, encoding="utf-8")
    cmd = [cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
           "-Wno-unused-parameter", "-Wno-unused-function", "-Wno-unused-variable", "-Wno-unused-but-set-variable",
           "-I" + str(headers), "-I" + str(VK), str(cpp), "-o", str(exe)]
    b = subprocess.run(cmd, capture_output=True, text=True, timeout=180)
    if b.returncode:
        raise SystemExit(f"FAIL: {name} did not compile:\n{b.stdout}{b.stderr}")
    r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
    if r.stdout:
        print(r.stdout, end="")
    if r.returncode:
        raise SystemExit(f"FAIL: {name}:\n{r.stderr}")


PRELUDE = r'''
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <utility>
#include <vector>
#include "depth_layouts.h"
static int fails = 0;
#define EXPECT(cond, msg) do { if (!(cond)) { std::fprintf(stderr, "FAIL: %s (line %d)\n", (msg), __LINE__); fails++; } } while (0)
static void logf(const char*, ...) {}
'''

# (the layouts each command buffer leaves its images in, as Khronos validation keeps them: a barrier's oldLayout must be the
# image's layout in that command buffer (or UNDEFINED), an attachment's or a transfer's the one its image is in, and a command
# buffer starts and ends with every depth image home)
MODEL = r'''
struct LayoutModel {
    std::map<std::pair<VkCommandBuffer, VkImage>, VkImageLayout> at;
    VkImageLayout home = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    std::vector<VkImage> colour;   // (colour images: GENERAL always)
    int barriers = 0, discards = 0;
    VkImageLayout of(VkCommandBuffer c, VkImage i) {
        if (std::find(colour.begin(), colour.end(), i) != colour.end()) return VK_IMAGE_LAYOUT_GENERAL;
        auto it = at.find({c, i});
        return it == at.end() ? home : it->second;
    }
    void barrier(VkCommandBuffer c, const VkImageMemoryBarrier2& b) {
        barriers++;
        if (b.oldLayout == VK_IMAGE_LAYOUT_UNDEFINED) discards++;
        else EXPECT(b.oldLayout == of(c, b.image), "a barrier's oldLayout is the layout its image is in on that command buffer");
        EXPECT(b.subresourceRange.baseMipLevel == 0 && b.subresourceRange.levelCount == VK_REMAINING_MIP_LEVELS &&
                   b.subresourceRange.baseArrayLayer == 0 && b.subresourceRange.layerCount == VK_REMAINING_ARRAY_LAYERS,
               "a layout change is of the whole image");
        EXPECT(b.srcStageMask && b.dstStageMask && b.dstAccessMask &&
                   (b.oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && !b.srcAccessMask ? true
                    : (b.srcAccessMask & (VK_ACCESS_2_MEMORY_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT)) != 0),
               "a layout change waits for the writes before and orders what follows");
        at[{c, b.image}] = b.newLayout;
    }
    void use(VkCommandBuffer c, VkImage i, VkImageLayout l, const char* what) {
        if (of(c, i) != l) std::fprintf(stderr, "  (%s: layout %d, the image is in %d)\n", what, (int)l, (int)of(c, i));
        EXPECT(of(c, i) == l, what);
    }
    bool all_home(VkCommandBuffer c) {
        for (const auto& [k, l] : at)
            if (k.first == c && l != home) return false;
        return true;
    }
};
static LayoutModel model;
static void vkCmdPipelineBarrier2(VkCommandBuffer c, const VkDependencyInfo* di) {
    for (uint32_t i = 0; i < di->imageMemoryBarrierCount; i++) model.barrier(c, di->pImageMemoryBarriers[i]);
}
'''


def rules_fixture():
    return PRELUDE + r'''
int main() {
    namespace dl = depth_layouts;
    EXPECT(dl::on_from(nullptr) && dl::on_from("1") && dl::on_from("") && dl::on_from("yes") && !dl::on_from("0"),
           "RX_VK_DEPTH_LAYOUTS: on unless 0");
    EXPECT(dl::on_for(nullptr, 0x1002) && dl::on_for("", 0x8086) && !dl::on_for(nullptr, 0x10DE) && !dl::on_for("", 0x10DE) &&
               dl::on_for("1", 0x10DE) && !dl::on_for("0", 0x1002), "unset: every GPU but NVIDIA's; set: as on_from");
    EXPECT(dl::home(true) == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL && dl::home(false) == VK_IMAGE_LAYOUT_GENERAL, "home");
    EXPECT(dl::read(true) == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL && dl::read(false) == VK_IMAGE_LAYOUT_GENERAL, "read");
    // (the depth target: samples, writes, open read-only)
    EXPECT(dl::attachment(true, false, true, false) == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, "written: home");
    EXPECT(dl::attachment(true, false, false, false) == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, "untouched: home");
    EXPECT(dl::attachment(true, true, false, false) == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, "sampled, not written: read-only");
    EXPECT(dl::attachment(true, false, false, true) == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
           "nothing written into a read-only pass: stays read-only");
    EXPECT(dl::attachment(true, false, true, true) == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
           "written after a read-only pass: home");
    EXPECT(dl::attachment(true, true, true, false) == VK_IMAGE_LAYOUT_GENERAL, "sampled and written: GENERAL");
    for (int k = 0; k < 8; k++)
        EXPECT(dl::attachment(false, k & 1, k & 2, k & 4) == VK_IMAGE_LAYOUT_GENERAL, "off: GENERAL whatever the draw");
    EXPECT(dl::sampled(true, false) == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL && dl::sampled(true, true) == VK_IMAGE_LAYOUT_GENERAL &&
               dl::sampled(false, false) == VK_IMAGE_LAYOUT_GENERAL, "a sampled depth texture's layout");
    EXPECT(dl::store(VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL) == VK_ATTACHMENT_STORE_OP_NONE &&
               dl::store(VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL) == VK_ATTACHMENT_STORE_OP_STORE &&
               dl::store(VK_IMAGE_LAYOUT_GENERAL) == VK_ATTACHMENT_STORE_OP_STORE, "a read-only depth target is not stored");
    const dl::Barrier b = dl::barrier(VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, true);
    EXPECT(b.old_layout == VK_IMAGE_LAYOUT_UNDEFINED && b.new_layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, "discard: oldLayout UNDEFINED");
    EXPECT(b.src_stage == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT && (b.src_access & VK_ACCESS_2_MEMORY_WRITE_BIT),
           "a discard still waits for the writes before (none lands after it)");
    EXPECT(dl::barrier(VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, false).old_layout == VK_IMAGE_LAYOUT_GENERAL, "kept");
    EXPECT(!dl::needed(false, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, true), "off: no barrier at all");
    EXPECT(!dl::needed(true, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, false) &&
               dl::needed(true, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, true), "a change to the same layout only to discard");
    EXPECT(dl::whole_image(0, 1, 1, 0, 1, 1, 6, 6) && !dl::whole_image(0, 1, 2, 0, 1, 1, 6, 6) &&
               !dl::whole_image(0, 1, 1, 0, 1, 4, 2, 2) && !dl::whole_image(0, 1, 1, 0, 1, 1, 2, 6) &&
               dl::whole_image(0, VK_REMAINING_MIP_LEVELS, 3, 0, VK_REMAINING_ARRAY_LAYERS, 6, 2, 2),
           "a whole-image clear: every level, layer and aspect");
    EXPECT(dl::clear_by_load(true, false, 0, 0, 1280, 720, 1280, 720), "a whole-area clear with no pass open: by the load");
    EXPECT(!dl::clear_by_load(true, true, 0, 0, 1280, 720, 1280, 720), "in a pass open home on these targets: in it");
    EXPECT(!dl::clear_by_load(true, false, 1, 0, 1279, 720, 1280, 720) && !dl::clear_by_load(true, false, 0, 0, 1280, 700, 1280, 720),
           "a part of the area: in the pass");
    EXPECT(!dl::clear_by_load(false, false, 0, 0, 1280, 720, 1280, 720) && !dl::clear_by_load(true, false, 0, 0, 0, 0, 0, 0),
           "off, or nothing to clear: as before");
    EXPECT(dl::view_word(0x1234, VK_IMAGE_LAYOUT_GENERAL) == 0x1234, "GENERAL: the view's word as before");
    EXPECT(dl::view_word(0x1234, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL) != 0x1234 &&
               dl::view_word(0x1234, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL) !=
                   dl::view_word(0x1234, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL),
           "another layout: another word");
    if (fails) return 1;
    std::puts("PASS: depth_layouts.h's rules");
}
'''


def create_fixture(tex):
    create = block(tex, "Texture* create(")
    init = between(create, "    // into GENERAL, and cleared", "    Texture* p = tex.get();")
    return PRELUDE + MODEL + r'''
static bool layouts_on = true;
static bool depth_layouts_on() { return layouts_on; }
static VkImageLayout depth_home_layout() { return depth_layouts::home(layouts_on); }
static VkCommandBuffer upload_cmd() { return reinterpret_cast<VkCommandBuffer>(0x201); }
static bool is_bc(VkFormat f) { return f == VK_FORMAT_BC3_UNORM_BLOCK; }
static bool is_astc(VkFormat f) { return f == VK_FORMAT_ASTC_4x4_UNORM_BLOCK; }
static std::vector<VkImageLayout> clears;
static void vkCmdClearDepthStencilImage(VkCommandBuffer, VkImage, VkImageLayout l, const VkClearDepthStencilValue*, uint32_t,
                                        const VkImageSubresourceRange* r) {
    EXPECT(r->levelCount == VK_REMAINING_MIP_LEVELS && r->layerCount == VK_REMAINING_ARRAY_LAYERS, "the whole image cleared");
    clears.push_back(l);
}
static void vkCmdClearColorImage(VkCommandBuffer, VkImage, VkImageLayout l, const VkClearColorValue*, uint32_t, const VkImageSubresourceRange*) {
    clears.push_back(l);
}
struct Made { VkImage image; VkFormat format; VkImageAspectFlags aspect; };
static std::vector<VkImageMemoryBarrier2> seen;
static void run(VkFormat format, bool depth, VkImageAspectFlags aspect, bool on) {
    layouts_on = on;
    model = LayoutModel{};
    model.home = depth ? depth_layouts::home(on) : VK_IMAGE_LAYOUT_GENERAL;
    clears.clear();
    Made x{reinterpret_cast<VkImage>(0x101), format, aspect};
    const VkCommandBuffer up = upload_cmd();
    model.at[{up, x.image}] = VK_IMAGE_LAYOUT_UNDEFINED;   // (a new image)
''' + init + r'''
    const bool compressed = is_bc(format) || is_astc(format);
    EXPECT(clears.size() == (compressed ? 0u : 1u), "cleared once, a compressed one not at all");
    if (depth) {
        EXPECT(clears[0] == (on ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL), "a depth image's clear: TRANSFER_DST_OPTIMAL (off: GENERAL)");
        EXPECT(model.of(up, x.image) == (on ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL),
               "a depth image is made home (off: GENERAL)");
    } else {
        if (!compressed) EXPECT(clears[0] == VK_IMAGE_LAYOUT_GENERAL, "a colour image's clear: GENERAL as before");
        EXPECT(model.of(up, x.image) == VK_IMAGE_LAYOUT_GENERAL, "a colour image is made GENERAL, as before");
    }
    EXPECT(model.barriers == (compressed ? 1 : 2), "its first change, and after the clear one more");
}
int main() {
    for (bool on : {true, false}) {
        run(VK_FORMAT_D32_SFLOAT, true, VK_IMAGE_ASPECT_DEPTH_BIT, on);
        run(VK_FORMAT_D24_UNORM_S8_UINT, true, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, on);
        run(VK_FORMAT_S8_UINT, true, VK_IMAGE_ASPECT_STENCIL_BIT, on);
        run(VK_FORMAT_R8G8B8A8_UNORM, false, VK_IMAGE_ASPECT_COLOR_BIT, on);
        run(VK_FORMAT_BC3_UNORM_BLOCK, false, VK_IMAGE_ASPECT_COLOR_BIT, on);
    }
    if (fails) return 1;
    std::puts("PASS: create(): a depth image UNDEFINED -> TRANSFER_DST_OPTIMAL -> cleared -> home; colour in GENERAL; all GENERAL off");
}
'''


def scope_fixture(tex, texh):
    decl = between(texh, "/// A texture with a depth or stencil aspect", "Set around a draw's sampled-texture lookups")
    impl = between(tex, "bool depth_layouts_on() {", "\n// ---- (Triforce, 11-19) Textures made and uploaded ahead")
    return PRELUDE + MODEL + r'''
struct Texture {
    VkImage image = VK_NULL_HANDLE;
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
};
struct { struct { uint32_t vendorID = 0x1002; } props; } dev;   // ((Triforce, 12-05) an AMD GPU: on when unset)
''' + decl + "\n" + impl + r'''
int main() {
    const VkCommandBuffer cmd = reinterpret_cast<VkCommandBuffer>(0x10);
    Texture colour{reinterpret_cast<VkImage>(0x20), VK_IMAGE_ASPECT_COLOR_BIT};
    Texture depth{reinterpret_cast<VkImage>(0x30), VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT};
    Texture other{reinterpret_cast<VkImage>(0x40), VK_IMAGE_ASPECT_DEPTH_BIT};
    Texture none{VK_NULL_HANDLE, VK_IMAGE_ASPECT_DEPTH_BIT};
    EXPECT(depth_layouts_on(), "on by default (RX_VK_DEPTH_LAYOUTS unset in the test)");
    EXPECT(is_depth_texture(&depth) && is_depth_texture(&other) && !is_depth_texture(&colour) && !is_depth_texture(nullptr), "is_depth_texture");
    EXPECT(depth_layout_for(&depth, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL &&
               depth_layout_for(&colour, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) == VK_IMAGE_LAYOUT_GENERAL, "depth_layout_for");
    {
        DepthLayoutScope s(cmd, &colour, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, true);
        DepthLayoutScope n(cmd, &none, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        DepthLayoutScope h(cmd, &depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    }
    EXPECT(model.barriers == 0, "a colour texture, one with no image, or home itself: nothing");
    {
        DepthLayoutScope s(cmd, &depth, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        EXPECT(model.of(cmd, depth.image) == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, "in the operation's layout while it lives");
    }
    EXPECT(model.barriers == 2 && model.all_home(cmd), "and home again after it");
    {
        DepthLayoutScope s(cmd, &depth, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, true);
        EXPECT(model.discards == 1, "discard: oldLayout UNDEFINED");
        s.end();
        EXPECT(model.all_home(cmd), "end(): home at once");
    }
    EXPECT(model.barriers == 4, "and nothing again at its end");
    {   // (a scope of the texture's image as it was: an image changed under it (a compaction's move) is still taken home)
        Texture moving = depth;
        DepthLayoutScope s(cmd, &moving, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
        moving.image = reinterpret_cast<VkImage>(0x31);
    }
    EXPECT(model.all_home(cmd), "the image it began with is the one taken home");
    // (the holds: a pass's or a dispatch's, kept on its command buffer by the thread that records it)
    const VkCommandBuffer other_cmd = reinterpret_cast<VkCommandBuffer>(0x11);
    EXPECT(depth_held(cmd, depth.image) == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, "not held: home");
    const int before = model.barriers;
    depth_hold(cmd, depth.image, depth.aspect, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    depth_hold(cmd, depth.image, depth.aspect, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    EXPECT(model.barriers == before + 1 && depth_held(cmd, depth.image) == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
           "held read-only: one change, the second asks nothing");
    EXPECT(depth_held(other_cmd, depth.image) == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, "another command buffer's: home");
    {   // (an operation on a held image: from the layout it is held in, and back to it)
        DepthLayoutScope s(cmd, &depth, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        EXPECT(model.of(cmd, depth.image) == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, "a copy of a held image: from where it is held");
        DepthLayoutScope same(cmd, &other, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    }
    EXPECT(model.of(cmd, depth.image) == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, "and held again after it");
    {
        DepthLayoutScope s(cmd, &depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);   // (an upscaler's input already read-only)
        EXPECT(model.barriers == before + 3, "a reader of an image held read-only: no change");
    }
    depth_hold(cmd, other.image, other.aspect, VK_IMAGE_LAYOUT_GENERAL);
    depth_hold(other_cmd, other.image, other.aspect, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    depth_hold(cmd, other.image, other.aspect, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    EXPECT(depth_held(cmd, other.image) == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, "held home: not held");
    depth_holds_release(cmd);
    EXPECT(model.all_home(cmd), "a recording's end: every image held on it home again");
    EXPECT(model.of(other_cmd, other.image) == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL &&
               depth_held(other_cmd, other.image) == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, "another command buffer's are kept");
    EXPECT(depth_holds_forget(other_cmd) == 1 && depth_held(other_cmd, other.image) == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
           "a command buffer begun anew forgets what it held");
    if (fails) return 1;
    std::puts("PASS: DepthLayoutScope and the holds: every change from where the image is on its command buffer, home at its end");
    return 0;
}
'''


def scope_off_fixture(tex, texh):
    # (the same functions with RX_VK_DEPTH_LAYOUTS=0 in the environment: not one barrier)
    return scope_fixture(tex, texh).replace("int main() {", r'''int main_on();
int main() {
#ifdef _WIN32
    _putenv("RX_VK_DEPTH_LAYOUTS=0");
#else
    setenv("RX_VK_DEPTH_LAYOUTS", "0", 1);
#endif
    const VkCommandBuffer cmd = reinterpret_cast<VkCommandBuffer>(0x10);
    Texture depth{reinterpret_cast<VkImage>(0x30), VK_IMAGE_ASPECT_DEPTH_BIT};
    EXPECT(!depth_layouts_on(), "RX_VK_DEPTH_LAYOUTS=0: off");
    EXPECT(depth_home_layout() == VK_IMAGE_LAYOUT_GENERAL && depth_read_layout() == VK_IMAGE_LAYOUT_GENERAL &&
               depth_layout_for(&depth, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) == VK_IMAGE_LAYOUT_GENERAL, "off: GENERAL for all of it");
    {
        DepthLayoutScope s(cmd, &depth, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, true);
        depth_hold(cmd, depth.image, depth.aspect, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
        depth_holds_release(cmd);
        depth_layout_barrier(cmd, depth.image, depth.aspect, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, true);
    }
    EXPECT(model.barriers == 0, "off: not one barrier");
    if (fails) return 1;
    std::puts("PASS: RX_VK_DEPTH_LAYOUTS=0: no layout change anywhere, GENERAL as before");
    return 0;
}
int main_on() {''', 1)


def draw_fixture(draw, tex, texh, layouts_on):
    targets_struct = block(draw, "struct Targets {")
    pass_struct = block(draw, "struct Pass {")
    held = between(draw, "void pass_hold(VkCommandBuffer cmd, Pass& ps, const Targets& at, VkImageLayout dl,",
                   "/// want: the depth textures the draw samples")
    begin = block(draw, "void begin_pass(VkCommandBuffer cmd, const Targets& at, const Pass::DepthHeld* want")
    clear = block(draw, "void clear_depth_stencil(VkCommandBuffer cmd, NvnState& s, float depth, bool depth_mask, uint32_t stencil,")
    colour_clear = block(draw, "void clear_color_target(VkCommandBuffer cmd, NvnState& s, int index, const float rgba[4], uint32_t mask) {")
    keep = between(colour_clear, "    // ((Triforce, 12-05) a colour clear leaves the depth target", "    begin_pass(cmd, at);")
    decl = between(texh, "/// A texture with a depth or stencil aspect", "Set around a draw's sampled-texture lookups")
    # ((Triforce, 12-05) the switch reads the GPU's vendor when unset: an AMD GPU's, on)
    impl = "static struct { struct { uint32_t vendorID = 0x1002; } props; } dev;\n" + between(
        tex, "bool depth_layouts_on() {", "\n// ---- (Triforce, 11-19) Textures made and uploaded ahead")
    set_off = "" if layouts_on else r'''#ifdef _WIN32
    _putenv("RX_VK_DEPTH_LAYOUTS=0");
#else
    setenv("RX_VK_DEPTH_LAYOUTS", "0", 1);
#endif
'''
    return PRELUDE + MODEL + r'''
struct Texture {
    VkImage image = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    uint32_t width = 1280, height = 720, levels = 1, layers = 1;
};
''' + decl + "\n" + impl + r'''
static bool depth_aspect(VkFormat f) { return f == VK_FORMAT_D32_SFLOAT || f == VK_FORMAT_D24_UNORM_S8_UINT; }
static bool has_stencil(VkFormat f) { return f == VK_FORMAT_D24_UNORM_S8_UINT || f == VK_FORMAT_S8_UINT; }
''' + targets_struct + ";\n" + pass_struct + r''';
struct ParLock { explicit ParLock(bool = true) {} };
struct NvnState { VkRect2D scissor{{0, 0}, {1280, 720}}; };
static Pass g_pass;
static Targets g_targets;
static Pass& pass() { return g_pass; }
static Targets targets(NvnState&) { return g_targets; }
static VkRect2D clear_rect(const NvnState& s, uint32_t, uint32_t) { return s.scissor; }
static bool work_since_barrier = false, pass_resuming = false;
static Targets pass_at;
static int64_t st_passes = 0, st_clears = 0;
static int begins = 0, ends = 0;
static void full_barrier(VkCommandBuffer, const char* = "") {}
static void pass_start_barrier(VkCommandBuffer) {}
static void pass_resume_barrier(VkCommandBuffer) {}
static void copy_block_attachment(VkCommandBuffer, const Texture&, VkImage, uint32_t, uint32_t, bool) {}
static bool texture_marked(const Texture*) { return true; }
static void texture_written(Texture*, const char* = "?") {}
static void texture_rendered(Texture*) {}
static void gprof_begin(VkCommandBuffer) {}
''' + held + r'''
static void end_pass(VkCommandBuffer) {   // (end_pass's own steps for the layouts: source_checks reads the rest)
    Pass& ps = pass();
    if (!ps.open) return;
    ps.open = false;
    ends++;
    pass_unhold(ps);
}
static void clear_after_draws(VkCommandBuffer cmd) { if (pass().open && pass().draws) end_pass(cmd); }
struct BeginRec {
    VkImageLayout depth_layout = VK_IMAGE_LAYOUT_UNDEFINED, stencil_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkAttachmentLoadOp depth_load = VK_ATTACHMENT_LOAD_OP_MAX_ENUM, stencil_load = VK_ATTACHMENT_LOAD_OP_MAX_ENUM;
    VkAttachmentStoreOp depth_store = VK_ATTACHMENT_STORE_OP_MAX_ENUM;
    float clear_depth = -1;
    uint32_t clear_stencil = 99;
};
static BeginRec last;
static void vkCmdBeginRendering(VkCommandBuffer c, const VkRenderingInfo* ri) {
    begins++;
    last = BeginRec{};
    for (uint32_t i = 0; i < ri->colorAttachmentCount; i++)
        EXPECT(ri->pColorAttachments[i].imageLayout == VK_IMAGE_LAYOUT_GENERAL, "colour attachments stay GENERAL");
    if (const VkRenderingAttachmentInfo* d = ri->pDepthAttachment) {
        last.depth_layout = d->imageLayout, last.depth_load = d->loadOp, last.depth_store = d->storeOp;
        last.clear_depth = d->clearValue.depthStencil.depth;
        model.use(c, g_pass.depth_tex->image, d->imageLayout, "the depth attachment's layout is its image's");
    }
    if (const VkRenderingAttachmentInfo* s = ri->pStencilAttachment) {
        last.stencil_layout = s->imageLayout, last.stencil_load = s->loadOp, last.clear_stencil = s->clearValue.depthStencil.stencil;
        model.use(c, g_pass.depth_tex->image, s->imageLayout, "the stencil attachment's layout is its image's");
        if (ri->pDepthAttachment)
            EXPECT(ri->pDepthAttachment->imageView == s->imageView && ri->pDepthAttachment->imageLayout == s->imageLayout,
                   "one view and one layout for depth and stencil");
    }
}
static int clear_atts = 0;
static void vkCmdClearAttachments(VkCommandBuffer, uint32_t, const VkClearAttachment*, uint32_t, const VkClearRect*) { clear_atts++; }
''' + begin + "\n" + clear + r'''
static void colour_clear_keeps(VkCommandBuffer cmd, NvnState& s) {   // (clear_color_target's own step for the layouts)
    Targets at = targets(s);
''' + keep + r'''    begin_pass(cmd, at);
}
static void sampled(const Texture& t, VkImageLayout l, Pass::DepthHeld* w) { *w = {&t, t.image, t.aspect, l}; }
static void recording_end(VkCommandBuffer cmd) { end_pass(cmd), depth_holds_release(cmd); }   // (draw_end_recording's)
int main() {
''' + set_off + r'''    const bool layouts_on = depth_layouts_on();
    EXPECT(layouts_on == ''' + ("true" if layouts_on else "false") + r''', "RX_VK_DEPTH_LAYOUTS as set");
    const VkCommandBuffer a = reinterpret_cast<VkCommandBuffer>(0x1), b = reinterpret_cast<VkCommandBuffer>(0x2);
    const VkImageLayout home = depth_layouts::home(layouts_on);
    model.home = home;
    Texture col{reinterpret_cast<VkImage>(0x10), VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT};
    Texture d32{reinterpret_cast<VkImage>(0x20), VK_FORMAT_D32_SFLOAT, VK_IMAGE_ASPECT_DEPTH_BIT};
    Texture d24s8{reinterpret_cast<VkImage>(0x30), VK_FORMAT_D24_UNORM_S8_UINT, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT};
    Texture shadow{reinterpret_cast<VkImage>(0x40), VK_FORMAT_D32_SFLOAT, VK_IMAGE_ASPECT_DEPTH_BIT};
    g_targets.n = 1;
    g_targets.color[0] = &col, g_targets.color_view[0] = reinterpret_cast<VkImageView>(0x100), g_targets.color_format[0] = col.format;
    g_targets.depth = &d32, g_targets.depth_view = reinterpret_cast<VkImageView>(0x200), g_targets.depth_format = d32.format;
    g_targets.width = 1280, g_targets.height = 720;
    NvnState s{};

    // 1. a plain pass: the depth target home, loaded and stored, no change
    begin_pass(a, g_targets);
    EXPECT(begins == 1 && last.depth_layout == home && last.depth_load == VK_ATTACHMENT_LOAD_OP_LOAD &&
               last.depth_store == VK_ATTACHMENT_STORE_OP_STORE && model.barriers == 0, "a plain pass: home, LOAD, STORE, no barrier");
    // 2. a draw sampling another depth texture (a shadow map) into the same targets: the pass begun again with it read-only
    Pass::DepthHeld want[2];
    sampled(shadow, depth_layouts::sampled(layouts_on, false), &want[0]);
    begin_pass(a, g_targets, want, 1);
    if (layouts_on) {
        EXPECT(ends == 1 && begins == 2, "a sampled depth texture not held yet: a new pass");
        EXPECT(model.of(a, shadow.image) == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, "held read-only by the pass");
        begin_pass(a, g_targets, want, 1);
        EXPECT(begins == 2, "the next draw sampling it: the same pass");
        begin_pass(a, g_targets);
        EXPECT(begins == 2, "a draw sampling nothing: the same pass, it stays held");
        end_pass(a);
        const int changes = model.barriers;
        begin_pass(a, g_targets, want, 1);
        EXPECT(begins == 3 && model.barriers == changes, "the next pass sampling it: still read-only, no change");
    } else {
        EXPECT(begins == 1 && model.barriers == 0, "off: one pass, no barrier, as before");
    }
    // 3. a draw sampling its own depth target, not writing it: read-only, not stored
    Targets ro = g_targets;
    ro.depth_layout = depth_layouts::attachment(layouts_on, true, false, false);
    sampled(d32, depth_layouts::sampled(layouts_on, false), &want[1]);
    begin_pass(a, ro, want, 2);
    if (layouts_on) {
        EXPECT(last.depth_layout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL && last.depth_store == VK_ATTACHMENT_STORE_OP_NONE,
               "sampled and not written: a read-only target, not stored");
        EXPECT(model.of(a, shadow.image) == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, "the shadow map still read-only");
    }
    // 4. a colour clear in that pass: no new pass for it
    const int before = begins;
    colour_clear_keeps(a, s);
    EXPECT(begins == before, "a colour clear keeps the depth target as the open pass has it");
    // 5. the same draw writing its target too: a feedback loop, GENERAL
    Targets fb = g_targets;
    fb.depth_layout = depth_layouts::attachment(layouts_on, true, true, false);
    sampled(d32, depth_layouts::sampled(layouts_on, true), &want[1]);
    begin_pass(a, fb, want, 2);
    EXPECT(last.depth_layout == VK_IMAGE_LAYOUT_GENERAL && last.depth_store == VK_ATTACHMENT_STORE_OP_STORE,
           "a feedback loop: GENERAL, stored");
    // 6. the depth clear of the whole area: the next pass's load, home
    clear_depth_stencil(a, s, 1.0f, true, 0, 0);
    if (layouts_on) {
        EXPECT(clear_atts == 0 && last.depth_load == VK_ATTACHMENT_LOAD_OP_CLEAR && last.clear_depth == 1.0f && last.depth_layout == home,
               "a whole-area depth clear: LOAD_OP_CLEAR in a new pass, home");
        EXPECT(model.of(a, d32.image) == home, "its target home for it");
    } else {
        EXPECT(clear_atts == 1 && last.depth_load == VK_ATTACHMENT_LOAD_OP_LOAD, "off: vkCmdClearAttachments, as before");
    }
    // 7. a second clear in that open pass: in it
    const int clears_before = clear_atts, begins_before = begins;
    clear_depth_stencil(a, s, 0.5f, true, 0, 0);
    EXPECT(clear_atts == clears_before + 1 && begins == begins_before, "a clear in a pass open home on its targets: in it");
    // 8. a part of the area: loaded, cleared in the pass
    end_pass(a);
    s.scissor = {{10, 10}, {200, 100}};
    clear_depth_stencil(a, s, 1.0f, true, 0, 0);
    EXPECT(last.depth_load == VK_ATTACHMENT_LOAD_OP_LOAD && clear_atts == clears_before + 2, "a part of the area: LOAD and a clear in the pass");
    s.scissor = {{0, 0}, {1280, 720}};
    // 9. D24S8: depth alone cleared keeps the stencil (loaded), stencil alone keeps the depth
    end_pass(a);
    g_targets.depth = &d24s8, g_targets.depth_view = reinterpret_cast<VkImageView>(0x300), g_targets.depth_format = d24s8.format;
    clear_depth_stencil(a, s, 1.0f, true, 7, 0);
    if (layouts_on)
        EXPECT(last.depth_load == VK_ATTACHMENT_LOAD_OP_CLEAR && last.stencil_load == VK_ATTACHMENT_LOAD_OP_LOAD,
               "a depth clear of D24S8: depth cleared, stencil loaded");
    end_pass(a);
    clear_depth_stencil(a, s, 1.0f, false, 7, 0xff);
    if (layouts_on)
        EXPECT(last.depth_load == VK_ATTACHMENT_LOAD_OP_LOAD && last.stencil_load == VK_ATTACHMENT_LOAD_OP_CLEAR && last.clear_stencil == 7,
               "a stencil clear of D24S8: stencil cleared to its value, depth loaded");
    // 10. a part's split: the recording ends (every image home), the next part's command buffer begins the pass again with what
    // it had
    Targets ro2 = g_targets;
    ro2.depth_layout = depth_layouts::attachment(layouts_on, true, false, false);
    sampled(d24s8, depth_layouts::sampled(layouts_on, false), &want[0]);
    sampled(shadow, depth_layouts::sampled(layouts_on, false), &want[1]);
    begin_pass(a, ro2, want, 2);
    const std::vector<Pass::DepthHeld> carried = g_pass.depth_noted;
    if (layouts_on) EXPECT(carried.size() == 2, "the pass notes its target and its sampled depth texture");
    recording_end(a);
    EXPECT(model.all_home(a), "a recording's end: every depth image home");
    begin_pass(b, ro2, carried.data(), carried.size());
    EXPECT(!layouts_on || model.of(b, d24s8.image) == ro2.depth_layout, "the next part: the target as it was");
    if (layouts_on) EXPECT(model.of(b, shadow.image) == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, "and the sampled one");
    const int resumed = begins;
    begin_pass(b, ro2, want, 2);
    EXPECT(begins == resumed, "the next draw of that pass: no new pass");
    // 11. a draw writing its target after a read-only pass: home again
    g_targets.depth_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    begin_pass(b, g_targets);
    EXPECT(model.of(b, d24s8.image) == home, "written: home again");
    recording_end(b);
    EXPECT(model.all_home(b), "every depth image home at the end");
    EXPECT(g_pass.depth_noted.empty(), "a pass ended notes nothing");
    if (!layouts_on) EXPECT(model.barriers == 0, "off: not one layout change");
    if (fails) return 1;
    std::printf("PASS: begin_pass, end_pass and clear_depth_stencil keep every command buffer's depth layouts right (%s)\n",
                layouts_on ? "on" : "RX_VK_DEPTH_LAYOUTS=0");
    return 0;
}
'''


def words_fixture(draw):
    words = between(draw, "void write_words(const VkWriteDescriptorSet& w, std::vector<uint64_t>& out) {",
                    "\n// ---- (Triforce) The sets of programs over the push limit")
    return PRELUDE + r'''
''' + words + r'''
int main() {
    VkDescriptorImageInfo info{reinterpret_cast<VkSampler>(0x5), reinterpret_cast<VkImageView>(0x6), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstBinding = 3, w.descriptorCount = 1, w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, w.pImageInfo = &info;
    std::vector<uint64_t> words, again;
    words_append(w, words);
    write_words(w, again);
    EXPECT(words == again, "write_words and words_append agree");
    EXPECT(words_same_store(w, words.data(), words.data() + words.size()) == 1, "the same write: the same words");
    info.imageLayout = VK_IMAGE_LAYOUT_GENERAL;   // (the same view, pushed by a draw in a feedback loop)
    EXPECT(words_same_store(w, words.data(), words.data() + words.size()) == 0, "the same view in another layout: pushed again");
    std::vector<uint64_t> general;
    words_append(w, general);
    EXPECT(general[2] == 0x6, "a GENERAL view's word is the view, as before");
    if (fails) return 1;
    std::puts("PASS: the pushed descriptors' words see a depth texture's layout change");
}
'''


def xfer_fixture(xfer, tex, texh, layouts_on):
    decl = between(texh, "/// A texture with a depth or stencil aspect", "Set around a draw's sampled-texture lookups")
    # ((Triforce, 12-05) the switch reads the GPU's vendor when unset: an AMD GPU's here, on; dev is defined after it)
    impl = between(tex, "bool depth_layouts_on() {",
                   "\n// ---- (Triforce, 11-19) Textures made and uploaded ahead").replace("dev.props.vendorID", "0x1002u")
    sub = block(xfer, "struct Sub {")
    b2t = block(xfer, "void copy_b2t(VkCommandBuffer cmd, NvnState& st, const nvn_p_copy_bt& p, bool to_image, bool cpu_done) {")
    t2t = block(xfer, "void copy_t2t(VkCommandBuffer cmd, NvnState& st, const nvn_p_copy_tt& p) {")
    clear = block(xfer, "void clear_tex(VkCommandBuffer cmd, NvnState& st, const nvn_p_clear_tex& p) {")
    on = "true" if layouts_on else "false"
    set_off = "" if layouts_on else r'''#ifdef _WIN32
    _putenv("RX_VK_DEPTH_LAYOUTS=0");
#else
    setenv("RX_VK_DEPTH_LAYOUTS", "0", 1);
#endif
'''
    return PRELUDE + MODEL + r'''
struct Texture {
    VkImage image = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageType type = VK_IMAGE_TYPE_2D;
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    uint32_t width = 64, height = 64, depth = 1, levels = 1, layers = 1, skip = 0, id = 1;
    uint64_t gpu = 0, bytes = 0, guest_size = 0;
    int nvn_format = 0;
    bool astc = false, bc = false, bc1 = false, bc_resized = false, gpu_written = false, uploaded = false, released = false,
         only_cleared = false;
};
''' + decl + "\n" + impl + r'''
struct NVNcopyRegion { int32_t xoffset = 0, yoffset = 0, zoffset = 0, width = 0, height = 0, depth = 1; };
struct nvn_tex { uint64_t gpu = 0; };
struct nvn_view { uint8_t set_levels = 0, set_layers = 0, base_level = 0, nlevels = 0; uint16_t min_layer = 0, nlayers = 0; };
struct nvn_p_copy_bt { uint64_t buf = 0; const nvn_tex* tex = nullptr; nvn_view view{}; uint8_t has_view = 0; NVNcopyRegion r{}; };
struct nvn_p_copy_tt { const nvn_tex* src = nullptr; const nvn_tex* dst = nullptr; nvn_view sv{}, dv{}; uint8_t has_sv = 0, has_dv = 0;
                       NVNcopyRegion sr{}, dr{}; int32_t flags = 0; };
union ClearColour { float f[4]; uint32_t u[4]; };
struct nvn_p_clear_tex { const nvn_tex* tex = nullptr; nvn_view view{}; uint8_t has_view = 0; NVNcopyRegion r{}; int32_t mask = 0xf; ClearColour c{}; };
constexpr int32_t NVN_COPY_FLAGS_LINEAR_FILTER_BIT = 1;
struct NvnState { int64_t copy_stride = 0; };
struct BufferRef { VkBuffer buffer = reinterpret_cast<VkBuffer>(0x99); uint64_t offset = 0; };
struct HostStub {
    const uint8_t* gpu_ptr(uint64_t, uint64_t*) { return nullptr; }
    uint64_t gpu_guest(uint64_t) { return 0; }
};
static HostStub host_obj;
static HostStub* host = &host_obj;
struct DevStub { VkPhysicalDevice physical = VK_NULL_HANDLE; struct { uint32_t vendorID = 0x1002; } props; };   // ((Triforce, 12-05) AMD)
static DevStub dev;
struct GprofSpan { uint64_t bytes = 0; GprofSpan(VkCommandBuffer, const char*) {} };
struct TextureAttachment { VkImageView view = VK_NULL_HANDLE; VkFormat format = VK_FORMAT_UNDEFINED; VkImage blocks = VK_NULL_HANDLE; };
''' + sub + r''';
static Texture* lookup(const nvn_tex* t) { return reinterpret_cast<Texture*>(static_cast<uintptr_t>(t->gpu)); }
static Texture* texture_get(const nvn_tex* t, bool) { return lookup(t); }
static bool b2t_gpu_on() { return true; }
static bool b2t_astc(const nvn_p_copy_bt&) { return false; }
static bool b2t_on_cpu(NvnState&, const nvn_p_copy_bt&, bool) { return false; }
static void log_big_copy(const char*, const Texture*, uint32_t, uint32_t, int, int, uint32_t, uint32_t, uint64_t) {}
static unsigned view_level(const nvn_view* v) { return v && v->set_levels ? v->base_level : 0; }
static unsigned view_layer(const nvn_view* v) { return v && v->set_layers ? v->min_layer : 0; }
static void warn(int, const char*) {}
static bool resolve(const nvn_tex* t, const nvn_view* v, bool has_v, const NVNcopyRegion& r, Sub& s, bool = false) {
    s.tex = lookup(t);
    s.aspect = s.tex->aspect == (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT) ? (VkImageAspectFlags)VK_IMAGE_ASPECT_DEPTH_BIT : s.tex->aspect;
    s.level = has_v && v->set_levels ? v->base_level : 0;
    s.layer = has_v && v->set_layers ? v->min_layer : 0;
    s.layers = 1, s.x = r.xoffset, s.y = r.yoffset, s.z = 0;
    s.w = (uint32_t)r.width, s.h = (uint32_t)r.height, s.d = 1, s.bpb = 4;
    return true;
}
static bool buffer_side(const NvnState&, const Sub&, uint64_t, uint64_t& size, VkBufferImageCopy&, BufferRef& span, bool) {
    size = 64 * 64 * 4, span = BufferRef{};
    return true;
}
static void end_pass(VkCommandBuffer) {}
static void full_barrier(VkCommandBuffer, const char* = "") {}
static void texture_written(Texture* t, const char* = "?") { t->gpu_written = true; }
static void memory_stamp_gpu(uint64_t, uint64_t) {}
static void texture_gpu_wrote(uint64_t, uint64_t) {}
static bool texture_bc1_to_bc3(Texture*, const char*) { return true; }
static bool texture_copy_into_bc(VkCommandBuffer, Texture*, uint32_t, uint32_t, int, int, Texture*, uint32_t, uint32_t, int, int, uint32_t,
                                 uint32_t, uint32_t) { return false; }
static void copy_block_attachment(VkCommandBuffer, const Texture&, VkImage, uint32_t, uint32_t, bool) {}
static TextureAttachment texture_attachment(Texture* t, const nvn_tex*, const nvn_view*) { return {reinterpret_cast<VkImageView>(0x500), t->format, VK_NULL_HANDLE}; }
static VkImageSubresourceLayers layers(const Sub& s) { return {s.aspect, s.level, s.layer, s.layers}; }
static VkOffset3D offset(const Sub& s) { return {s.x, s.y, s.z}; }
static VkExtent3D extent(const Sub& s) { return {s.w, s.h, s.d}; }
static bool size_compatible(const Sub& a, const Sub& b) { return a.bpb == b.bpb && a.bw == b.bw && a.bh == b.bh; }
static VkFormatFeatureFlags tiling_features(VkFormat) { return VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT; }
static int format_class(VkFormat) { return 0; }
static void vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice, VkFormat, VkFormatProperties* fp) {
    fp->optimalTilingFeatures = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
}
static const VkCommandBuffer cmd0 = reinterpret_cast<VkCommandBuffer>(0x1);
static std::vector<VkImageLayout> used;
static void vkCmdCopyBufferToImage(VkCommandBuffer c, VkBuffer, VkImage i, VkImageLayout l, uint32_t, const VkBufferImageCopy*) {
    model.use(c, i, l, "a buffer-to-image copy's layout"), used.push_back(l);
}
static void vkCmdCopyImageToBuffer(VkCommandBuffer c, VkImage i, VkImageLayout l, VkBuffer, uint32_t, const VkBufferImageCopy*) {
    model.use(c, i, l, "an image-to-buffer copy's layout"), used.push_back(l);
}
static void vkCmdCopyImage(VkCommandBuffer c, VkImage s, VkImageLayout sl, VkImage d, VkImageLayout dl, uint32_t, const VkImageCopy*) {
    model.use(c, s, sl, "a copy's source layout"), model.use(c, d, dl, "a copy's destination layout"), used.push_back(sl), used.push_back(dl);
}
static void vkCmdBlitImage(VkCommandBuffer c, VkImage s, VkImageLayout sl, VkImage d, VkImageLayout dl, uint32_t, const VkImageBlit*, VkFilter) {
    model.use(c, s, sl, "a blit's source layout"), model.use(c, d, dl, "a blit's destination layout"), used.push_back(sl), used.push_back(dl);
}
static void vkCmdResolveImage(VkCommandBuffer c, VkImage s, VkImageLayout sl, VkImage d, VkImageLayout dl, uint32_t, const VkImageResolve*) {
    model.use(c, s, sl, "a resolve's source layout"), model.use(c, d, dl, "a resolve's destination layout");
}
static void vkCmdClearDepthStencilImage(VkCommandBuffer c, VkImage i, VkImageLayout l, const VkClearDepthStencilValue*, uint32_t,
                                        const VkImageSubresourceRange*) {
    model.use(c, i, l, "a depth clear's layout"), used.push_back(l);
}
static void vkCmdClearColorImage(VkCommandBuffer c, VkImage i, VkImageLayout l, const VkClearColorValue*, uint32_t, const VkImageSubresourceRange*) {
    model.use(c, i, l, "a colour clear's layout"), used.push_back(l);
}
static VkImage rendered;
static void vkCmdBeginRendering(VkCommandBuffer c, const VkRenderingInfo* ri) {
    if (ri->pDepthAttachment) model.use(c, rendered, ri->pDepthAttachment->imageLayout, "a region clear's depth attachment"), used.push_back(ri->pDepthAttachment->imageLayout);
}
static void vkCmdClearAttachments(VkCommandBuffer, uint32_t, const VkClearAttachment*, uint32_t, const VkClearRect*) {}
static void vkCmdEndRendering(VkCommandBuffer) {}
''' + b2t + "\n" + t2t + "\n" + clear + r'''
int main() {
''' + set_off + r'''    const bool layouts_on = depth_layouts_on();
    EXPECT(layouts_on == ''' + on + r''', "RX_VK_DEPTH_LAYOUTS as set");
    const VkImageLayout home = depth_layouts::home(layouts_on);
    model.home = home;
    const auto want = [&](VkImageLayout l) { return layouts_on ? l : VK_IMAGE_LAYOUT_GENERAL; };
    NvnState st{};
    Texture d1{reinterpret_cast<VkImage>(0x11), VK_FORMAT_D32_SFLOAT, VK_IMAGE_TYPE_2D, VK_IMAGE_ASPECT_DEPTH_BIT};
    Texture d2{reinterpret_cast<VkImage>(0x12), VK_FORMAT_D32_SFLOAT, VK_IMAGE_TYPE_2D, VK_IMAGE_ASPECT_DEPTH_BIT};
    Texture c1{reinterpret_cast<VkImage>(0x13), VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT};
    Texture arr{reinterpret_cast<VkImage>(0x14), VK_FORMAT_D32_SFLOAT, VK_IMAGE_TYPE_2D, VK_IMAGE_ASPECT_DEPTH_BIT};
    arr.layers = 4;
    model.colour.push_back(c1.image);
    nvn_tex n1{reinterpret_cast<uintptr_t>(&d1)}, n2{reinterpret_cast<uintptr_t>(&d2)}, nc{reinterpret_cast<uintptr_t>(&c1)},
        na{reinterpret_cast<uintptr_t>(&arr)};
    const NVNcopyRegion whole{0, 0, 0, 64, 64, 1}, part{0, 0, 0, 32, 32, 1};

    nvn_p_copy_bt bt{0x1000, &n1, {}, 0, whole};
    used.clear(), copy_b2t(cmd0, st, bt, true, false);
    EXPECT(used.size() == 1 && used[0] == want(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL), "into a depth texture: TRANSFER_DST_OPTIMAL");
    used.clear(), copy_b2t(cmd0, st, bt, false, false);
    EXPECT(used.size() == 1 && used[0] == want(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL), "out of a depth texture: TRANSFER_SRC_OPTIMAL");
    nvn_p_copy_bt btc{0x1000, &nc, {}, 0, whole};
    used.clear(), copy_b2t(cmd0, st, btc, true, false);
    EXPECT(used.size() == 1 && used[0] == VK_IMAGE_LAYOUT_GENERAL, "a colour texture: GENERAL as before");
    EXPECT(model.all_home(cmd0), "every depth image home after the copies");

    nvn_p_copy_tt tt{&n1, &n2, {}, {}, 0, 0, whole, whole};
    used.clear(), copy_t2t(cmd0, st, tt);
    EXPECT(used.size() == 2 && used[0] == want(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) && used[1] == want(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL),
           "depth to depth: TRANSFER_SRC -> TRANSFER_DST");
    nvn_p_copy_tt tb{&n1, &n2, {}, {}, 0, 0, whole, part};
    used.clear(), copy_t2t(cmd0, st, tb);
    EXPECT(used.size() == 2 && used[0] == want(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) && used[1] == want(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL),
           "a scaled depth blit: TRANSFER_SRC -> TRANSFER_DST");
    nvn_view layer1{};
    layer1.set_layers = 1, layer1.min_layer = 1;
    nvn_p_copy_tt same{&na, &na, {}, layer1, 0, 1, whole, whole};
    used.clear(), copy_t2t(cmd0, st, same);
    EXPECT(used.size() == 2 && used[0] == VK_IMAGE_LAYOUT_GENERAL && used[1] == VK_IMAGE_LAYOUT_GENERAL,
           "between two layers of one depth image: GENERAL on both sides");
    EXPECT(model.all_home(cmd0), "every depth image home after the copies");

    const int discards = model.discards;
    nvn_p_clear_tex cw{&n1, {}, 0, whole, 0xf, {{1.0f, 0, 0, 0}}};
    used.clear(), clear_tex(cmd0, st, cw);
    EXPECT(used.size() == 1 && used[0] == want(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL), "a whole clear: TRANSFER_DST_OPTIMAL");
    EXPECT(model.discards == discards + (layouts_on ? 1 : 0), "the whole image cleared: its contents dropped");
    nvn_p_clear_tex ca{&na, {}, 0, whole, 0xf, {{1.0f, 0, 0, 0}}};
    used.clear(), clear_tex(cmd0, st, ca);
    EXPECT(model.discards == discards + (layouts_on ? 1 : 0), "one layer of four: kept");
    rendered = d1.image;
    nvn_p_clear_tex cp{&n1, {}, 0, part, 0xf, {{1.0f, 0, 0, 0}}};
    used.clear(), clear_tex(cmd0, st, cp);
    EXPECT(used.size() == 1 && used[0] == home, "a region clear's depth attachment: home");
    nvn_p_clear_tex cc{&nc, {}, 0, whole, 0xf, {{0, 0, 0, 0}}};
    used.clear(), clear_tex(cmd0, st, cc);
    EXPECT(used.size() == 1 && used[0] == VK_IMAGE_LAYOUT_GENERAL, "a colour clear: GENERAL as before");
    EXPECT(model.all_home(cmd0), "every depth image home after the clears");
    if (layouts_on) {   // (a depth texture a pass or a dispatch of this command buffer left read-only: from there, and back)
        depth_hold(cmd0, d1.image, d1.aspect, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
        used.clear(), copy_b2t(cmd0, st, bt, false, false);
        EXPECT(used.size() == 1 && used[0] == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL &&
                   model.of(cmd0, d1.image) == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, "a copy of a held texture: from where it is, and back");
        used.clear(), clear_tex(cmd0, st, cw);
        EXPECT(used.size() == 1 && used[0] == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL &&
                   model.of(cmd0, d1.image) == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, "a clear of a held texture: the same");
        depth_holds_release(cmd0);
        EXPECT(model.all_home(cmd0), "home at the recording's end");
    }
    if (!layouts_on) EXPECT(model.barriers == 0, "off: not one layout change");
    if (fails) return 1;
    std::printf("PASS: vk_xfer.cpp's copies and clears of depth textures (%s)\n", layouts_on ? "on" : "RX_VK_DEPTH_LAYOUTS=0");
}
'''


def source_checks():
    bad = []
    draw, tex, texh = read("vk_draw.cpp"), read("vk_texture.cpp"), read("vk_texture.h")
    temporal, fsr3_inputs, dump = read("vk_temporal.cpp"), read("vk_fsr3_inputs.cpp"), read("vk_dump.cpp")
    fx, aa = read("reshade/fx_runtime.cpp"), read("vk_aa.cpp")

    def need(ok, why):
        if not ok:
            bad.append(why)

    build = block(draw, "void build_descriptors(")
    need("dwr.depth_samples.push_back(" in build and "depth_img ? depth_read_layout() : VK_IMAGE_LAYOUT_GENERAL" in build,
         "build_descriptors: every sampled depth texture noted and bound read-only")
    fn = block(draw, "void draw(VkCommandBuffer cmd, NvnState& s, const DrawArgs& d) {")
    risk = fn.index("last_desc_depth_fb || (depth_writes && depth_sampled_has(gfx_depth_sampled(), at.depth))")
    need(risk < fn.index("const bool same_gens ="), "draw(): a draw that may be in a feedback loop builds its own descriptors")
    need(fn.index("begin_pass(cmd, at, depth_want.data(), depth_want.size());") > fn.index("depth_layouts::attachment(true, samples_target"),
         "draw(): the depth target's layout and the sampled ones decided before its pass")
    need(fn.index("dwd.imgs[x.img].imageLayout = depth_layouts::sampled(") < fn.index("bind_descriptors(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p)"),
         "draw(): the descriptors' layouts set before they are pushed")
    after_bind = fn[fn.index("bind_descriptors(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p)"):]
    need("gfx_depth_sampled() = dwd.depth_samples;" in after_bind and "last_desc_depth_fb = depth_fb;" in after_bind,
         "draw(): the bound descriptors' depth textures kept for the draws that reuse them")
    disp = block(draw, "void dispatch(VkCommandBuffer cmd, NvnState& s, uint32_t x, uint32_t y, uint32_t z, uint64_t indirect) {")
    need(disp.index("for (const DepthSample& x : dw().depth_samples) depth_hold(cmd, x.image, x.aspect, depth_read_layout());") <
         disp.index("vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);") and disp.index("end_pass(cmd);") <
         disp.index("depth_hold("), "dispatch(): its sampled depth textures read-only for it (its pass ended first)")
    fb = block(draw, "bool fallback_record(VkCommandBuffer cmd, Program& p, const DrawArgs& d) {")
    need(fb.index("end_pass(cmd);") < fb.index("depth_hold(cmd, x.image, x.aspect, dw().imgs[x.img].imageLayout);") <
         fb.index("bind_descriptors(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p)"),
         "fallback_record(): the mesh fallback's task and mesh dispatches have its depth textures in their descriptors' layouts")
    end = block(draw, "void end_pass(VkCommandBuffer cmd) {")
    need(end.index("vkCmdEndRendering(cmd);") < end.index("pass_unhold(ps);") < end.index("note_pass_end(cmd);") and
         "depth_hold" not in end and "depth_layout_barrier" not in end,
         "end_pass(): nothing recorded for the layouts (its depth images stay as they are on the command buffer)")
    rec_end = block(draw, "void draw_end_recording(VkCommandBuffer cmd) {")
    need("depth_holds_release(cmd);" in rec_end and rec_end.index("end_pass(cmd);") < rec_end.index("depth_holds_release(cmd);"),
         "draw_end_recording(): every depth image home, outside a pass")
    need("depth_holds_forget(cmd)" in block(draw, "void draw_begin_recording(int slot, VkCommandBuffer cmd, uint64_t value) {"),
         "draw_begin_recording(): a command buffer begun anew holds nothing")
    replay = read("vk_replay.cpp")
    sub = block(replay, "void submit_recording(Recording& r, bool signal_value = true, uint64_t signal_at = 0, bool part = false) {")
    need(sub.index("draw_end_recording(r.cmd);") < sub.index("host_read_barrier(r.cmd);") < sub.index("vkEndCommandBuffer(r.cmd);"),
         "submit_recording(): a recording's depth images home before its end")
    need(replay.count("        draw_end_recording(c);   // ((Triforce, 12-05) its depth images home: depth_layouts.h)\n        host_read_barrier(c);") == 2 and
         replay.count("draw_begin_recording(") == 3 and replay.count("vkEndCommandBuffer(j->r->cmd);") == 2,
         "the parallel replay's segments: each takes its depth images home before its end (and no other recording begins or ends)")
    resume = block(draw, "void pass_carry_resume(VkCommandBuffer cmd, bool go) {")
    need("begin_pass(cmd, pass_carry_at, held.data(), held.size());" in resume,
         "pass_carry_resume(): a pass a part's split ended is begun again with the depth textures it held")
    for name in ("void write_words(", "void words_append(", "int words_same_store("):
        need("depth_layouts::view_word((uint64_t)i.imageView, i.imageLayout)" in block(draw, name), name + ": a layout change is a change")

    for marker in ("bool upload_all_zero(", "bool upload_inner(Texture& tex, const Ranges* dirty) {"):
        body = block(tex, marker)
        need("vkCmdClearDepthStencilImage(upload_cmd(), tex.image, VK_IMAGE_LAYOUT_GENERAL" not in body and
             "DepthLayoutScope dl(c, &tex, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL" in body, marker + ": a depth clear or upload in TRANSFER_DST_OPTIMAL")
    up = block(tex, "bool upload_inner(Texture& tex, const Ranges* dirty) {")
    need(up.count("depth_layout_for(&tex, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)") == 3, "upload_inner: its two copies and its clear")
    compact = block(tex, "void compact_step(")
    need("const DepthLayoutScope src_dl(cmd, t, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);" in compact and
         "vkCmdCopyImage(cmd, t->image, src_layout, image, dst_layout," in compact and
         "depth_layout_barrier(cmd, image, t->aspect, dst_layout, depth_layout_for(t, depth_home_layout()));" in compact,
         "compact_step: a depth texture's move from TRANSFER_SRC to TRANSFER_DST, the new image home")
    flush = block(tex, "bool flushable(const Texture& t) {")
    need("t.aspect != VK_IMAGE_ASPECT_COLOR_BIT" in flush, "the write-backs (flush_record, the bakes) take colour textures alone")
    need("tex->aspect != VK_IMAGE_ASPECT_COLOR_BIT" in block(tex, "VkImageView twin3d_view("), "a flat texture's 3D copy is colour alone")

    need("const DepthLayoutScope depth_read(cmd, o.depth, depth_read_layout());" in block(temporal, "int fsr3_motion("),
         "fsr3_motion: the scene's depth read-only for FSR 3.1's redraws")
    chain = block(temporal, "           VkFormat in_format, VkFormat out_format) {\n    State& s = st();")
    need(chain.index("DepthLayoutScope depth_read(cmd, cam.depth, depth_read_layout());") < chain.index("prep();") and
         chain.index("depth_read.end();") < chain.index("engine.e->evaluate(cmd, f)"),
         "chain: the scene's depth read-only for the inputs pass and the redraws, home before the engine")
    need("{s.point, dview, VK_IMAGE_LAYOUT_GENERAL}" not in temporal and
         "const VkDescriptorImageInfo ii{s.point, dview, depth_read_layout()};" in temporal,
         "vk_temporal.cpp: the scene's depth bound read-only wherever it is sampled")
    prep = block(fsr3_inputs, "bool prepare(VkCommandBuffer cmd, Texture* in, VkImageView in_view, Frame& out, bool linear) {")
    need("const DepthLayoutScope depth_read(cmd, cam.depth, depth_read_layout());" in prep and
         "{s.point, dview, depth_read_layout()}" in prep, "fsr3_inputs::prepare: the scene's depth read-only for its pass")
    need("const DepthLayoutScope dl(cmd, tex, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);" in dump and
         "vkCmdCopyImageToBuffer(cmd, tex->image, depth_layout_for(tex, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)" in dump,
         "vk_dump.cpp: a depth dump in TRANSFER_SRC_OPTIMAL")
    need("b.depth ? depth_read_layout() : VK_IMAGE_LAYOUT_GENERAL" in fx and
         "const DepthLayoutScope depth_read(cmd, depth ? depth_texture : nullptr, depth_read_layout());" in fx,
         "ReShade: the gameplay depth read-only while the preset samples it")
    ao = block(aa, "void ao_after(State& s, VkCommandBuffer cmd, VkImageView src, VkImageView dst, uint32_t w, uint32_t h) {")
    need("const DepthLayoutScope depth_read(cmd, cam.depth_texture, depth_read_layout());" in ao and
         ao.index("depth_read(") < ao.index("pass(s, cmd, P_AO,") and "pass(s, cmd, P_AO_APPLY, put, put_samplers, &pc, sizeof pc, w, h, cam.depth);" in ao,
         "Evil HD's ambient occlusion and light shafts: the scene's depth read-only while they sample it")
    need("depth && views[i] == depth ? depth_read_layout() : VK_IMAGE_LAYOUT_GENERAL" in block(aa, "void pass(State& s, VkCommandBuffer cmd, int p,"),
         "vk_aa.cpp pass(): the depth view bound read-only")
    # (no layout of the new ones but behind the switch: with RX_VK_DEPTH_LAYOUTS=0 every one of them is GENERAL)
    for name, text in (("vk_temporal.cpp", temporal), ("vk_fsr3_inputs.cpp", fsr3_inputs), ("vk_dump.cpp", dump),
                       ("reshade/fx_runtime.cpp", fx), ("vk_aa.cpp", aa), ("vk_xfer.cpp", read("vk_xfer.cpp"))):
        need("DEPTH_STENCIL_READ_ONLY_OPTIMAL" not in text and "DEPTH_STENCIL_ATTACHMENT_OPTIMAL" not in text,
             name + ": a depth layout written out instead of the switch's (depth_read_layout, depth_layout_for)")
    return bad


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="clang++")
    p.add_argument("--headers", required=True, type=Path)
    a = p.parse_args()
    tex, texh, draw, xfer = read("vk_texture.cpp"), read("vk_texture.h"), read("vk_draw.cpp"), read("vk_xfer.cpp")
    with tempfile.TemporaryDirectory(prefix="target-layouts-") as tmp_s:
        tmp = Path(tmp_s)
        env_was = os.environ.pop("RX_VK_DEPTH_LAYOUTS", None)
        try:
            build_and_run(a.cxx, a.headers, "rules", rules_fixture(), tmp)
            build_and_run(a.cxx, a.headers, "create", create_fixture(tex), tmp)
            build_and_run(a.cxx, a.headers, "scope", scope_fixture(tex, texh), tmp)
            build_and_run(a.cxx, a.headers, "scope_off", scope_off_fixture(tex, texh), tmp)
            build_and_run(a.cxx, a.headers, "draw_on", draw_fixture(draw, tex, texh, True), tmp)
            build_and_run(a.cxx, a.headers, "draw_off", draw_fixture(draw, tex, texh, False), tmp)
            build_and_run(a.cxx, a.headers, "words", words_fixture(draw), tmp)
            build_and_run(a.cxx, a.headers, "xfer_on", xfer_fixture(xfer, tex, texh, True), tmp)
            build_and_run(a.cxx, a.headers, "xfer_off", xfer_fixture(xfer, tex, texh, False), tmp)
        finally:
            if env_was is not None:
                os.environ["RX_VK_DEPTH_LAYOUTS"] = env_was
    bad = source_checks()
    if bad:
        raise SystemExit("FAIL:\n" + "\n".join("  " + b for b in bad))
    print("PASS: depth and stencil targets in their layouts: every operation from home and back, passes, clears, copies, consumers")


if __name__ == "__main__":
    main()
