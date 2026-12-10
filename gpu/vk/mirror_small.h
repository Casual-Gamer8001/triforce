// ((Triforce, 12-08) RX_VK_MIRROR_SMALL) Few pool mirrors on AMD's Windows driver on a GCN 1 to 4 GPU (no game, no GPU: a rule;
// vk_memory.cpp mirror_budget and mirror_make read it).
//
// That driver stops the whole PC (a bugcheck in amdkmdag.sys: 0x50 PAGE_FAULT_IN_NONPAGED_AREA, or 0x7E with C0000005)
// building a page-table update for Windows' VIDMM_PAGE_TABLE::Convert64K_4K while it pages an allocation in (kernel dumps of
// an RX 580 on driver 0x800106: VidMmWorkerThreadProc -> PageInOneAllocation -> CommitVirtualAddressRange ->
// Convert64K_4K -> UpdatePageTable -> DdiBuildPagingBuffer -> amdkmdag.sys). Every mirror made, freed, bound or evicted is
// a page-in or a page-table change. What kept two cards up there (that RX 580, and an RX 580 2048SP on AMD's current
// driver, the latter at no frame-rate cost): a mirrors' budget of 256 MB, and no mirror made while VRAM is over 90% of
// what the driver allows (RX_VK_MIRROR_TIGHT's rule). So on such a card, by default:
//   - the budget is 256 MB where RX_VK_MIRROR_MB does not set it;
//   - RX_VK_MIRROR_TIGHT's rule is on.
// RX_VK_MIRROR_SMALL=0: neither, as before; =1: both on any card; unset: AMD's own Windows driver on GCN 1 to 4 (by PCI device
// id: RADV and the other drivers on the same cards are not that driver, and Vega and every later AMD GPU is not GCN 1 to 4).
#pragma once

#include <cstdint>
#include <cstdlib>

namespace mkwvk::mirror_small {

constexpr uint64_t kBudgetBytes = uint64_t{256} << 20;
constexpr int kTightPct = 90;

/// AMD's GCN 1 to 4 GPUs (GFX6 to GFX8: HD 7000 and 8000, R7 and R9 200 and 300, RX 400 and 500) by PCI device id:
/// Oland, Bonaire, Hainan (0x6600-0x667F); Tahiti, Hawaii, Polaris 10 and 11 (0x6780-0x67FF); Pitcairn, Cape Verde
/// (0x6800-0x683F); Topaz, Tonga (0x6900-0x693F); Polaris 22 / RX Vega M (0x694C-0x694F); Polaris 12 (0x6980-0x699F);
/// Polaris 10's RX 580 2048SP / 590 GME (0x6FDF); Fiji (0x7300). TeraScale (0x6700-0x677F, 0x6840-0x685F, 0x6880-0x68FF),
/// Vega (0x6860-0x687F, 0x69A0-0x69AF, 0x66A0-0x66AF) and every RDNA id are not
inline bool amd_gcn_id(uint32_t device_id) {
    return (device_id >= 0x6600u && device_id <= 0x667Fu) || (device_id >= 0x6780u && device_id <= 0x67FFu) ||
           (device_id >= 0x6800u && device_id <= 0x683Fu) || (device_id >= 0x6900u && device_id <= 0x693Fu) ||
           (device_id >= 0x694Cu && device_id <= 0x694Fu) || (device_id >= 0x6980u && device_id <= 0x699Fu) ||
           device_id == 0x6FDFu || device_id == 0x7300u;
}

struct Choice {
    bool on = false;
    const char* why = "";
};
/// env: RX_VK_MIRROR_SMALL (null or empty: unset). windows: the build is Windows'. amd_driver: the device's driver is AMD's
/// own (VK_DRIVER_ID_AMD_PROPRIETARY)
inline Choice choose(const char* env, bool windows, bool amd_driver, uint32_t vendor_id, uint32_t device_id) {
    if (env && *env) return atoi(env) != 0 ? Choice{true, "RX_VK_MIRROR_SMALL=1"} : Choice{false, "RX_VK_MIRROR_SMALL=0"};
    if (windows && amd_driver && vendor_id == 0x1002 && amd_gcn_id(device_id))
        return {true, "AMD's Windows driver on a GCN 1 to 4 GPU, which stopped the PC paging mirrors in"};
    return {false, "not AMD's Windows driver on a GCN 1 to 4 GPU"};
}

}  // namespace mkwvk::mirror_small
