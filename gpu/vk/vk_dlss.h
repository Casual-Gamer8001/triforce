// NVIDIA DLSS Super Resolution, one of the temporal upscaler's engines (vk_temporal.h; vk_dlss.cpp). Built in only with
// NVIDIA's NGX SDK (HOOKSHOT_NGX, scripts/ngx_sdk.py: Linux and Windows); without it these say DLSS is not there and the
// game's network runs.
#pragma once

#include <vector>

#include "vk_internal.h"

namespace mkwvk {

struct TemporalEngine;

/// Whether this build has DLSS in it (HOOKSHOT_NGX)
bool dlss_built();
/// Why DLSS cannot be chosen here (the Insert menu's Upscaler row says it), DLSS_OK when it can or is not known yet
enum DlssWhy { DLSS_OK, DLSS_NOT_BUILT, DLSS_ENV_OFF, DLSS_NEEDS_RTX, DLSS_NEEDS_DRIVER, DLSS_NO_RUNTIME,
               DLSS_RUNTIME_NOT_ASCII, DLSS_NGX_FAILED, DLSS_NOT_STARTED, DLSS_WHY_COUNT };
DlssWhy dlss_why();
/// Asks NGX once whether DLSS runs on this device, so dlss_why knows before the first upscale (the menu, when it opens).
/// Nothing off an NVIDIA device with NGX's extensions, or in a build without DLSS
void dlss_probe();
/// ((Triforce) 12-02) Linux: whether NGX says DLSS frame generation runs on this device, which the Frame generation row's
/// "NVIDIA DLSS" choices wait for (vk_menu.cpp dlssg_offered). NGX is asked once (NVSDK_NGX_Parameter_FrameGeneration_Available,
/// the runtime's version logged then); false off an NVIDIA device, in a build without NGX, or before the device is made.
/// Windows asks Streamline instead (vk_dlssg.cpp), so this is not used there
bool dlss_fg_available();
/// The instance's extensions DLSS needs, added to `want` when the loader has them (all: what it has)
void dlss_instance_extensions(std::vector<const char*>& want, const std::vector<VkExtensionProperties>& all);
/// The device's extensions DLSS needs, added to `want` when the device has them
void dlss_device_extensions(std::vector<const char*>& want, const std::vector<VkExtensionProperties>& all);
/// DLSS as the temporal upscaler's engine (DLSS and DLAA on the Upscaler row); nullptr in a build without it
const TemporalEngine* dlss_engine();
/// (Triforce, 11-22, the performance audit's PRESENT-36, after Source A's and Source B's) The card's video memory for the
/// DLSS model row's CNN rule (upscaler_rows.h cnn_for_vram: the K row draws with preset E under 7 GB), in bytes; 0 unless
/// RX_VK_DLSS_CNN_VRAM=1 (off by default: the picture is the owner's call). DLSS's preset and the menu's row both ask
/// this, so they agree. In every build
uint64_t dlss_cnn_vram();

/// ((Triforce) 12-02) NVIDIA DLSS frame generation through NGX itself (the DLSS-G runtime libnvidia-ngx-dlssg.so.* beside DLSS's in
/// the game's ngx folder), not through Streamline, which is Windows-only. The Frame generation row's "NVIDIA DLSS" choices
/// (opts.dlssg) have their made frames from it (vk_framegen.cpp ngx_fg_frames). A game frame: its picture (the backbuffer, the
/// output size) and the scene's depth and motion at the render size (vk_fsr3_inputs.h), all in GENERAL layout
struct DlssFgFrame {
    VkImage color = VK_NULL_HANDLE;
    VkImageView color_view = VK_NULL_HANDLE;
    VkFormat color_format = VK_FORMAT_UNDEFINED;
    uint32_t width = 0, height = 0;
    VkImage depth_image = VK_NULL_HANDLE, motion_image = VK_NULL_HANDLE;
    VkImageView depth = VK_NULL_HANDLE, motion = VK_NULL_HANDLE;   ///< R32F reversed; RG16F render pixels toward the frame before
    uint32_t render_w = 0, render_h = 0;
    float projection[16]{}, clip_to_prev[16]{}, view[12]{};      ///< row major, clip = M * position (vk_fsr3_inputs.h)
    float jitter[2]{};
    float near_plane = 0.1f, far_plane = 1000.0f, fov_y = 1.0f;
    bool flip_depth = false, reset = false;
    bool hdr = false;   ///< the picture is HDR Native's (A2B10G10R10 PQ or RGBA16F), not 8-bit SDR
};
/// Whether NGX failed to create or evaluate DLSS frame generation in this run: it stays off for the session, with one log
/// line and no retry each frame (docs/framegen-resource-failure.md); the frames come from FSR 3.1 or the renderer's own
bool dlss_fg_failed();
/// How many frames it can make between two of the game's (NGX's MultiFrameCountMax), 0 when it cannot run here
int dlss_fg_max_frames();
/// The DLSS-G runtime's version NGX loads ("310.9.16", from the newest libnvidia-ngx-dlssg.so.* it is offered), "" when it
/// cannot run here or NGX is not asked yet (dlss_fg_available asks)
const char* dlss_fg_version();
/// Records the made frame `index` (1..count) of `count` between the frame before and `f` into `out` (the output size, the
/// backbuffer's format, GENERAL). false: not made (the caller makes its own). NGX records into `cmd` itself: the recorder's
/// B_DIRECT boundary goes before and note_work after, on the thread that records the frame (threaded replay or not)
bool dlss_fg_frame(VkCommandBuffer cmd, const DlssFgFrame& f, int count, int index, VkImage out, VkImageView out_view);

} // namespace mkwvk
