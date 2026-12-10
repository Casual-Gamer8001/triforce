"""AMD FSR 3.1 frame interpolation's optical flow at half the display's size (gpu/vk/vk_fsr3fi.cpp, RX_VK_FSR_FG_HALF_FLOW=1;
off unless set): when it is taken, the images it makes, and what the passes are given.

vk_fsr3fi.cpp's optical_flow_half_res, all_images, ensure_made and prepare are compiled with stand-ins and run: off, the
flow is the display's size at every size and GPU (7 levels, 240x135 blocks at 1920x1080); on, at 1080p and more on an
integrated GPU and 1440p and more on a discrete one, half of it (6 levels on the luma's levels 1 to 6: 120x68 blocks at
1920x1080, 180x113 at 2880x1800), the luma itself still the display's size with 7 levels, and the flow's seventh level let
go at a resize into half size. generate's constants and passes are read: the flow's scale and size, the half resolution
mode, each level's luma size and count, the luma levels one up. scripts/fsr3_shaders.py's FI_PATCHES 6 rounds the flow's
size in blocks up at half size alone (AMD's truncation at the display's), and that rounding, done in floats as the GPU
does, gives the flow image's size at the sizes it is taken at.

    python -I -B tests/test_fsr3fi_half_flow.py --headers <Vulkan-Headers/include> [--cxx g++]
"""
import argparse
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from srccut import block  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{vulkan_headers}"]
ROOT = Path(__file__).resolve().parents[1]

HARNESS = r'''
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#define VK_NO_PROTOTYPES
#define VK_USE_64_BIT_PTR_DEFINES 0
#include <vulkan/vulkan.h>

using VmaAllocation = void*;
constexpr uint32_t kMaxMade = 7;
constexpr uint32_t kOfLevels = 7;
constexpr uint32_t kOfBlockSize = 8;
constexpr uint32_t kPyramidMips = 13;
constexpr uint32_t kScdHistogramWidth = 256 * (3 * 3);
constexpr uint32_t kCountersBytes = 16;
enum PassId : size_t { P_COUNT = 1 };
struct PassInfo { int id; };
static const PassInfo PASSES[P_COUNT] = {{0}};
struct Pipeline { VkPipeline pipeline = VK_NULL_HANDLE; };
struct {
    VkPhysicalDevice physical = (VkPhysicalDevice)(uintptr_t)1;
    VkPhysicalDeviceProperties props{};
} dev;

static int checks = 0, failures = 0;
#define CHECK(cond) do { checks++; if (!(cond)) { failures++; std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); } } while (0)

static void logf(const char*, ...) {}
static bool capable() { return true; }
static void make_uniform_layout() {}
static bool make_sampler() { return true; }
static bool create_buffer(VkDeviceSize, VkBufferUsageFlags, bool, VkBuffer& b, VmaAllocation&, void*) {
    b = (VkBuffer)(uintptr_t)0x5000;
    return true;
}
static bool make_pipeline(Pipeline& p, const PassInfo&) { p.pipeline = (VkPipeline)(uintptr_t)0x6000; return true; }
static void vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice, VkFormat, VkFormatProperties* p) {
    p->optimalTilingFeatures = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
}

@STRUCTS@

static State g;
static uint64_t next_img = 0x1000;
static int live_images = 0;

static void drop_image(Image& t) {
    if (t.image) live_images--;
    t = Image{};
}
static bool make_image(Image& t, VkFormat format, uint32_t w, uint32_t h, uint32_t levels = 1) {
    drop_image(t);
    t.image = (VkImage)(uintptr_t)(next_img++);
    t.view = (VkImageView)(uintptr_t)(next_img++);
    t.width = std::max(1u, w), t.height = std::max(1u, h), t.level_count = std::max(1u, levels), t.format = format;
    t.levels.assign(t.level_count, t.view);
    live_images++;
    return true;
}

@FUNCTIONS@

static bool display(uint32_t w, uint32_t h, uint32_t rw, uint32_t rh) {
    g.width = 0;   // (a size of its own each time: prepare makes the images again)
    return prepare(w, h, rw, rh, VK_FORMAT_R8G8B8A8_UNORM, 1);
}

int main() {
    // (off: the switch read once, unset; the flow the display's size whatever the GPU)
    CHECK(!optical_flow_half_res(1920, 1080, true) && !optical_flow_half_res(3840, 2160, false));
    for (const VkPhysicalDeviceType type : {VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU}) {
        dev.props.deviceType = type;
        CHECK(display(1920, 1080, 1280, 720));
        CHECK(!g.of_half_res && g.of_width == 1920 && g.of_height == 1080 && g.of_levels == 7);
        CHECK(g.flow_width[0] == 240 && g.flow_height[0] == 135 && g.flow_width[6] == 4 && g.flow_height[6] == 3);
        CHECK(g.of_flow[0][6].image && g.of_flow[1][6].image && g.of_vector.width == 240 && g.of_vector.height == 135);
    }
    for (Image* t : all_images()) drop_image(*t);
    CHECK(live_images == 0);
    std::printf("off: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
'''

ON = r'''
int main() {
    // (on: at 1080p and more on an integrated GPU, 1440p and more on a discrete one, never below 16 pixels a side)
    CHECK(!optical_flow_half_res(1280, 720, true) && !optical_flow_half_res(1280, 800, true));
    CHECK(optical_flow_half_res(1920, 1080, true) && optical_flow_half_res(2880, 1800, true));
    CHECK(!optical_flow_half_res(1920, 1080, false) && optical_flow_half_res(2560, 1440, false));
    CHECK(optical_flow_half_res(3840, 2160, false) && !optical_flow_half_res(15, 200000, true));

    dev.props.deviceType = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    CHECK(display(1280, 720, 854, 480));   // (below 1080p: the display's size, 7 levels, 160x90 blocks)
    CHECK(!g.of_half_res && g.of_width == 1280 && g.of_height == 720 && g.of_levels == 7);
    CHECK(g.flow_width[0] == 160 && g.flow_height[0] == 90 && g.of_flow[0][6].image && g.of_flow[1][6].image);

    CHECK(display(1920, 1080, 1280, 720));   // (half: 960x540, 6 levels, 120x68 blocks; the seventh level let go)
    CHECK(g.of_half_res && g.of_width == 960 && g.of_height == 540 && g.of_levels == 6);
    CHECK(g.flow_width[0] == 120 && g.flow_height[0] == 68 && g.flow_width[6] == 0 && g.flow_height[6] == 0);
    CHECK(g.of_vector.width == 120 && g.of_vector.height == 68 && g.of_confidence.width == 120 && g.of_confidence.height == 68);
    CHECK(g.of_luma[0].width == 1920 && g.of_luma[0].height == 1080 && g.of_luma[0].level_count == 7);
    CHECK(!g.of_flow[0][6].image && !g.of_flow[1][6].image && g.of_flow[0][5].image && g.of_flow[1][5].image);

    CHECK(display(2880, 1800, 1920, 1200));   // (1440x900: 180x113 blocks)
    CHECK(g.of_half_res && g.of_width == 1440 && g.of_height == 900 && g.of_levels == 6);
    CHECK(g.flow_width[0] == 180 && g.flow_height[0] == 113);

    dev.props.deviceType = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    CHECK(display(1920, 1080, 1280, 720));   // (a discrete GPU at 1080p: the display's size again, the seventh level made)
    CHECK(!g.of_half_res && g.of_width == 1920 && g.of_height == 1080 && g.of_levels == 7);
    CHECK(g.flow_width[0] == 240 && g.flow_height[0] == 135 && g.of_flow[0][6].image && g.of_flow[1][6].image);

    for (Image* t : all_images()) drop_image(*t);
    CHECK(live_images == 0);
    std::printf("on: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
'''


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    p.add_argument("--headers", required=True, help="Vulkan-Headers include directory")
    a = p.parse_args()
    inc = Path(a.headers) / "include" if (Path(a.headers) / "include").is_dir() else Path(a.headers)

    fi = (ROOT / "gpu/vk/vk_fsr3fi.cpp").read_text(encoding="utf-8")
    structs = "\n".join([block(fi, "struct Image {") + ";", block(fi, "struct State {") + ";"])
    fns = "\n".join(block(fi, m) for m in ("bool optical_flow_half_res(", "std::vector<Image*> all_images()",
                                           "bool ensure_made(", "bool prepare("))
    off = HARNESS.replace("@STRUCTS@", structs).replace("@FUNCTIONS@", fns)
    on = off[:off.index("int main() {")] + ON
    with tempfile.TemporaryDirectory(prefix="fsr3fi-half-flow-") as tmp:
        for name, code, env in (("off", off, None), ("on", on, "1")):
            cpp = Path(tmp) / (name + ".cpp")
            exe = Path(tmp) / (name + (".exe" if os.name == "nt" else ""))
            cpp.write_text(code, encoding="utf-8")
            subprocess.run([a.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
                            "-Wno-unused-function", "-I" + str(inc), str(cpp), "-o", str(exe)], check=True)
            run_env = dict(os.environ)
            run_env.pop("RX_VK_FSR_FG_HALF_FLOW", None)
            if env:
                run_env["RX_VK_FSR_FG_HALF_FLOW"] = env
            subprocess.run([str(exe)], check=True, env=run_env, timeout=60)

    gen = block(fi, "uint32_t generate(")
    for needle in (
        "k.optical_flow_scale[0] = 1.0f / (float)g.of_width, k.optical_flow_scale[1] = 1.0f / (float)g.of_height;",
        "k.optical_flow_half_res_mode = g.of_half_res ? 1 : 0;",
        "level.input_luma_resolution[0] = (int32_t)g.of_width, level.input_luma_resolution[1] = (int32_t)g.of_height;",
        "level.pyramid_level_count = g.of_levels;",
        "for (uint32_t l = 0; l < g.of_levels; l++) {",
        "const uint32_t mip_shift = g.of_half_res ? 1u : 0u;",
        "for (int32_t l = (int32_t)g.of_levels - 1; l >= 0; l--) {",
        "const uint32_t luma_w = std::max(1u, g.of_width >> l), luma_h = std::max(1u, g.of_height >> l);",
    ):
        if needle not in gen:
            raise SystemExit("FAIL: vk_fsr3fi.cpp generate() lacks: " + needle)
    if gen.count("level(g.of_luma[p], (uint32_t)l + mip_shift), level(g.of_luma[q], (uint32_t)l + mip_shift)") != 2:
        raise SystemExit("FAIL: vk_fsr3fi.cpp generate(): the search and the scale do not both take the luma's levels one up")
    # (slot 0, the luma's own passes, at the display's size: the OfConstants as made, with uw x uh)
    if "of.input_luma_resolution[0] = uw, of.input_luma_resolution[1] = uh;" not in gen:
        raise SystemExit("FAIL: vk_fsr3fi.cpp generate(): the luma's passes are no longer given the display's size")

    shaders = (ROOT / "scripts/fsr3_shaders.py").read_text(encoding="utf-8")
    if ("cbFI.opticalFlowHalfResMode != 0" not in shaders or
            "ceil((1.0 / cbFI.opticalFlowScale) / FfxFloat32x2(cbFI.opticalFlowBlockSize.xx) - 1e-4)" not in shaders):
        raise SystemExit("FAIL: scripts/fsr3_shaders.py lacks FI_PATCHES 6 (the flow's size rounded up at half size)")

    def f32(x):
        return struct.unpack("f", struct.pack("f", x))[0]
    for of_w, of_h in ((960, 540), (1440, 900), (1280, 720), (1920, 1080), (683, 384)):
        got = tuple(int(math.ceil(f32(f32(1.0 / f32(1.0 / f32(n))) / 8.0) - 1e-4)) for n in (of_w, of_h))
        if got != ((of_w + 7) // 8, (of_h + 7) // 8):
            raise SystemExit("FAIL: the rounded flow size %r for %dx%d is not the flow image's" % (got, of_w, of_h))
    print("PASS: AMD FSR 3.1's optical flow at half size, off unless RX_VK_FSR_FG_HALF_FLOW=1; its images, constants and size")


if __name__ == "__main__":
    main()
