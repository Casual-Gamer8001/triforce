// (hookshot) Workarounds for one GPU vendor's or driver's behaviour, chosen from the device's properties alone: who made it
// (vendorID), whose driver it runs (driverID, and driverInfo where a driver names its compiler) and what kind of GPU it is.
// vendor_fixes() is plain code with no Vulkan calls, so tests/test_vendor_fixes.py runs it on made-up devices: each fix on
// the GPUs it is for and on no other, and NVIDIA's driver with none of them (the GPU every row of the game was checked on).
// Each one has an RX_VK_ switch to force it on (1) or off (0) on any GPU, to test it where it is not needed.
#pragma once

#include <cstdint>
#include <cstdlib>
#include <cstring>

#include <vulkan/vulkan_core.h>

namespace mkwvk {

struct VendorFacts {
    uint32_t vendor_id = 0;
    VkDriverId driver_id{};
    VkPhysicalDeviceType device_type = VK_PHYSICAL_DEVICE_TYPE_OTHER;
    const char* driver_info = "";   // (VkPhysicalDeviceDriverProperties::driverInfo)
    // ((Triforce, 11-22, MEM-23) VkPhysicalDeviceVulkan11Features::storageInputOutput16. True until the device says otherwise,
    // so facts made without it name no GCN card: radv_gcn)
    bool storage_io16 = true;
};

struct VendorFixes {
    // Out-of-bounds texel fetches answered with zero in the shader (emit_spirv_image.cpp EmitImageFetch). Vulkan leaves such a
    // fetch undefined without robustImageAccess, which Hookshot does not turn on; NVIDIA's GPUs (the Switch 2's among them)
    // return zero (measured on an RTX 3090: every texture type, past each edge, the last level and the last sample). The ground fog's shader reads depth at points projected off screen near the edges, and on AMD (RX 9070) those
    // pixels took the other branch: a pale stepped box at the left, right and top edges. Every GPU but NVIDIA's. RX_VK_FETCH_BOUNDS
    bool fetch_bounds = false;
    // isnan(x) as a test of x's bits, not OpIsNan (emit_spirv_floating_point.cpp IsNan), for AMD's older Windows shader compiler
    // (the driver branch for RDNA 1 and 2, RX 5000 and RX 6000: its driverInfo names the "AMD proprietary shader compiler" where
    // the RDNA 3 and 4 driver names LLPC; the test of driverInfo is totk-pc-recomp's vk_caps.c, MIT). Players of OoT ports on
    // those cards saw black and white blocks where a NaN test did not hold. The colour outputs' NaN guard is such a test too.
    // RX_VK_NAN_BITS
    bool nan_bits = false;
    // Gathers nudged by 1/512 of a texel, so that the four texels a gather picks match Maxwell's at texel edges
    // (emit_spirv_image.cpp ImageGatherSubpixelOffset, Eden's, which Hookshot had never turned on). Eden and Lichii turn it on
    // for these drivers (the AMD and Intel ones, and the mobile ones Eden runs on): shadow edges drawn as dashed lines without it.
    // RX_VK_GATHER_OFFSET
    bool gather_offset = false;
    // ((Triforce, 11-30) Robust buffer access on (vk_main.cpp: robustBufferAccess and robustBufferAccess2), whatever the Debug
    // tab's Robust buffers row says, for Intel's Windows driver. With it off (the row's default since 11-17) an Arc B570, an
    // Arc Pro B70 and an Arc A770 lost the device at the title's first button press, all three in the frame the file select
    // first draws, at the draws of its text (program 0ed5737e4ec64d5d, whose vertex stage reads each glyph's 224 bytes from
    // a storage buffer by its instance, unchecked: the game's own global loads) or just before them; an Arc B580 with the row
    // On went through the same frame and played on. Out-of-range buffer reads are dropped then, not followed to an unmapped
    // address. Not in the translation (but for what fetch_bounds_buffers leaves to it, which the program cache's stamp
    // counts, on these GPUs alone). RX_VK_ROBUST (vk_main.cpp's switch, read there before this) forces it either way
    bool robust_buffers = false;
};

/// Which of the fixes the device needs (before the RX_VK_ switches: vendor_fixes_env)
/// AMD's driver for RDNA 1 and 2 (RX 5000 and RX 6000 cards, and the integrated GPUs of those two generations): the branch
/// whose driverInfo names the "AMD proprietary shader compiler", where the one for RDNA 3 and 4 names LLPC. The NaN tests by
/// bits are for it (nan_bits), and on Windows the task + mesh draws through the compute fallback (vk_main.cpp)
inline bool amd_older_compiler(const VendorFacts& f) {
    return f.driver_id == VK_DRIVER_ID_AMD_PROPRIETARY && f.driver_info && std::strstr(f.driver_info, "proprietary shader compiler");
}

/// ((Triforce, 11-22, the performance audit's MEM-23 and PIPE-56, after Source A's) AMD's GCN 1 to 4 GPUs under Mesa's RADV
/// (GFX6 to GFX8: the HD 7000 cards to the RX 400 and 500 ones), told by the one thing RADV reports differently there: no
/// 16-bit storage input and output, which Vega and every later GPU has. Never true under another driver (AMD's own
/// Windows driver on the same cards is not RADV), nor for NVIDIA or Intel. It names the cards; it changes nothing by itself
inline bool radv_gcn(const VendorFacts& f) {
    return f.driver_id == VK_DRIVER_ID_MESA_RADV && !f.storage_io16;
}

inline VendorFixes vendor_fixes(const VendorFacts& f) {
    VendorFixes x;
    x.fetch_bounds = f.vendor_id != 0x10DE;
    x.nan_bits = amd_older_compiler(f);
    switch (f.driver_id) {
    case VK_DRIVER_ID_AMD_PROPRIETARY:
    case VK_DRIVER_ID_AMD_OPEN_SOURCE:
    case VK_DRIVER_ID_MESA_RADV:
    case VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS:
    case VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA:
    case VK_DRIVER_ID_QUALCOMM_PROPRIETARY:
    case VK_DRIVER_ID_MESA_TURNIP:
        x.gather_offset = true;
        break;
    default:
        break;
    }
    x.robust_buffers = f.driver_id == VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS;
    return x;
}

/// The RX_VK_ switches over them: 0 off, anything else on, unset as the device has it. get: getenv, or a test's own
template <class Get> void vendor_fixes_env(VendorFixes& x, Get get) {
    const auto over = [&](const char* name, bool& v) {
        if (const char* e = get(name); e && *e) v = std::atoi(e) != 0;
    };
    over("RX_VK_FETCH_BOUNDS", x.fetch_bounds);
    over("RX_VK_NAN_BITS", x.nan_bits);
    over("RX_VK_GATHER_OFFSET", x.gather_offset);
    over("RX_VK_ROBUST", x.robust_buffers);
}

} // namespace mkwvk
