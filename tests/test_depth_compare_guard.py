"""A depth comparison of a view whose format has none (gpu/vk/vk_draw.cpp guard_depth_comparison; no game, no GPU).

In the Deku Tree and the Water Temple a shader that samples with a depth comparison was given an R32_SFLOAT colour view:
VUID-vkCmdDraw-None-06479 under Khronos validation on an RTX 4070, undefined in Vulkan. Such a view is bound as nothing (the
null descriptor, or the dummy without one), as a texture that is not there is: on every GPU but NVIDIA's by default, whose
hardware compares such a view as the Switch's does (RX_VK_DEPTH_COMPARE_GUARD=1: there too; =0: never).

Cuts depth_compare_features, depth_compare_guard_on and guard_depth_comparison out of vk_draw.cpp and runs them against a
stand-in vkGetPhysicalDeviceFormatProperties2: a depth format's view is kept, a colour one that has the comparison is kept, one
that has none is let go on AMD's GPU by default and on NVIDIA's only with the switch, and never with it at 0. Also checks that
kept_texture guards a comparison's view before it is kept, and that a cached look gives the view's own format.

    python -I -B tests/test_depth_compare_guard.py --headers <Vulkan-Headers/include> [--cxx g++]
"""
import argparse
import os
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{vulkan_headers}"]

ROOT = Path(__file__).resolve().parents[1]


def block(text, marker):
    """From marker to the brace closing its first one"""
    if text.count(marker) != 1:
        raise SystemExit("FAIL: not found once: " + marker)
    start = text.index(marker)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


FIXTURE = r"""
#include <vulkan/vulkan_core.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
struct Props { uint32_t vendorID = 0x1002; };
struct { VkPhysicalDevice physical = (VkPhysicalDevice)0x1; Props props; } dev;
struct Texture { int id; };
template <class... T> void logf(const char*, T...) {}
bool is_depth_format(VkFormat f) { return f == VK_FORMAT_D32_SFLOAT || f == VK_FORMAT_D16_UNORM || f == VK_FORMAT_D24_UNORM_S8_UINT; }
int asked = 0;
void vkGetPhysicalDeviceFormatProperties2(VkPhysicalDevice, VkFormat f, VkFormatProperties2* p) {
    asked++;
    VkFormatProperties3* p3 = (VkFormatProperties3*)p->pNext;
    p3->optimalTilingFeatures = VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_BIT;
    if (f == VK_FORMAT_D32_SFLOAT || f == VK_FORMAT_R16_UNORM)   // (R16_UNORM: a colour format this stand-in compares in)
        p3->optimalTilingFeatures |= VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_DEPTH_COMPARISON_BIT;
}
/* CUT */
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)
int main(int argc, char** argv) {
    const std::string vendor = argc > 1 ? argv[1] : "amd";
    dev.props.vendorID = vendor == "nvidia" ? 0x10DE : 0x1002;
    const bool on = argc > 2 ? argv[2][0] == '1' : vendor != "nvidia";
    Texture t{7};
    auto run = [&](VkFormat f) {
        VkImageView v = (VkImageView)0x99;
        Texture* p = &t;
        guard_depth_comparison(v, p, f, 0x1234);
        return v != VK_NULL_HANDLE && p == &t;
    };
    CHECK(run(VK_FORMAT_D32_SFLOAT) && run(VK_FORMAT_D24_UNORM_S8_UINT));   // (depth views: always kept)
    CHECK(run(VK_FORMAT_R16_UNORM));                                         // (a colour format that compares: kept)
    CHECK(run(VK_FORMAT_R32_SFLOAT) == !on);                                 // (one that has none: let go when on)
    CHECK(run(VK_FORMAT_UNDEFINED));                                         // (not known: kept)
    {
        VkImageView v = VK_NULL_HANDLE;   // (nothing bound: nothing to do)
        Texture* p = nullptr;
        guard_depth_comparison(v, p, VK_FORMAT_R32_SFLOAT, 1);
        CHECK(!v && !p);
    }
    const int before = asked;
    run(VK_FORMAT_R32_SFLOAT);
    CHECK(!on || asked == before);   // (a format's features asked once, then kept)
    std::printf("ok %s %s\n", vendor.c_str(), on ? "on" : "off");
    return 0;
}
"""


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--headers", type=Path, required=True)
    p.add_argument("--cxx", default="g++")
    a = p.parse_args()
    draw = (ROOT / "gpu" / "vk" / "vk_draw.cpp").read_text(encoding="utf-8")
    cut = "\n".join(block(draw, m) for m in ("VkFormatFeatureFlags2 depth_compare_features(VkFormat format) {",
                                            "bool depth_compare_guard_on() {",
                                            "void guard_depth_comparison(VkImageView& view, Texture*& texture, VkFormat format, uint32_t handle) {"))
    kept = block(draw, "VkSampler kept_texture(")
    if "if (compare) guard_depth_comparison(*view, *tex, last_view_format, handle);" not in kept or \
            kept.index("guard_depth_comparison(") > kept.index("keep(*e, kTex, in,"):
        raise SystemExit("FAIL: kept_texture does not guard a depth comparison's view before it is kept")
    look = block(draw, "VkImageView texture_view_of(")
    if "last_view_format = it->second.format;" not in look or "view ? last_view_format : VK_FORMAT_UNDEFINED" not in look:
        raise SystemExit("FAIL: texture_view_of's cached looks do not give the view's own format")
    loader = (ROOT / "gpu" / "vk" / "vk_loader.h").read_text(encoding="utf-8")
    if "X(vkGetPhysicalDeviceFormatProperties2)" not in loader:
        raise SystemExit("FAIL: vk_loader.h does not load vkGetPhysicalDeviceFormatProperties2")
    with tempfile.TemporaryDirectory(prefix="depth-compare-") as tmp:
        cpp = Path(tmp) / "guard.cpp"
        exe = Path(tmp) / ("guard" + (".exe" if os.name == "nt" else ""))
        cpp.write_text(FIXTURE.replace("/* CUT */", cut), encoding="utf-8")
        subprocess.run([a.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
                        "-I" + str(a.headers), str(cpp), "-o",
                        str(exe)], check=True)
        base = {k: v for k, v in os.environ.items() if k != "RX_VK_DEPTH_COMPARE_GUARD"}
        for vendor, env, expect in (("amd", None, "1"), ("nvidia", None, "0"), ("nvidia", "1", "1"), ("amd", "0", "0")):
            e = dict(base)
            if env is not None:
                e["RX_VK_DEPTH_COMPARE_GUARD"] = env
            subprocess.run([str(exe), vendor, expect], env=e, check=True, timeout=20)
    print("PASS: a depth comparison of a colour view with none bound as nothing (by default off NVIDIA's GPUs), depth "
          "views and comparable ones kept, the switch over it")


if __name__ == "__main__":
    main()
