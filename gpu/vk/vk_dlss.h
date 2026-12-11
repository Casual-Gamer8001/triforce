// NVIDIA DLSS Super Resolution, one of the temporal upscaler's engines (vk_temporal.h; vk_dlss.cpp). Built in only with
// NVIDIA's NGX SDK (HOOKSHOT_NGX, scripts/ngx_sdk.py: Linux and Windows); without it these say DLSS is not there and the
// game's network runs.
#pragma once

#include <vector>

#include "dlss_nr_settings.h"
#include "dlss_nr_support.h"
#include "nr_metrics.h"
#include "vk_internal.h"

namespace mkwvk {

struct TemporalEngine;
struct TemporalFrame;
struct TemporalImage;

/// Whether this build has DLSS in it (HOOKSHOT_NGX)
bool dlss_built();

// ---- ((Triforce) DLSS 5, NVIDIA's neural rendering (NGX feature 18): after the temporal upscaler, before the HUD ----
/// The model's working size this frame, a percent of the picture (the DLSS 5 page's Model resolution row)
int dlss_nr_scale();
/// Each present (vk_temporal.cpp temporal_idle, the chain's lock held): a check asked for (dlss_nr_retry) made on this
/// thread, and what DLSS 5 made let go once no upscaler has drawn for 120 frames
void dlss_nr_idle();
bool dlss_nr_pending();   // (a check asked for (dlss_nr_retry) waits for the recording thread)
/// Before the process exits (vk_main.cpp mkwvk_close_asked): DLSS 5 made no more, and what it made let go by the recording
/// thread once the frames that used it are done on the GPU, waited for (2 s at most, 0.5 s with no frame presented)
void dlss_nr_close();
/// dlss_nr_close was asked: each present lets DLSS 5's memory go (vk_temporal.cpp temporal_idle)
bool dlss_nr_closing();
/// Something of DLSS 5's is wanted or made: the DLSS 5 row On where it can run (dlss_nr_offered), or what it made not let go
/// yet. With it false the presents and FSR 3.1's dispatch take no lock for it (vk_temporal.cpp temporal_idle, vk_fsr3.cpp
/// fsr3_upscale)
bool dlss_nr_active();
/// The model over the upscaler's picture (vk_temporal.cpp chain, pre_fsr3; vk_fsr3.cpp fsr3_upscale through
/// temporal_nr_over), with the chain's lock held: true with result the picture to show instead of f.output; false, nothing
/// done (off, not available, or failed: the upscaler's picture is shown). native_hdr: f.output holds linear HDR light (the
/// scene before the bloom, or an RGBA16F scene's picture), which the model sees through its proxy
bool dlss_nr_chain(VkCommandBuffer cmd, TemporalFrame& f, bool native_hdr, TemporalImage& result);
/// The Insert menu's DLSS 5 rows show (vk_menu.cpp row_shown): NVIDIA's model, nvngx_dlssnr.dll, is in one of the folders NGX
/// searches for DLSS's runtime (runtime_dirs: RX_VK_DLSS_DIR, the game's ngx folder, LOCALAPPDATA's Hookshot/ngx), or
/// (Windows) the known community FP16 one in such a folder's fp16 folder (dlss_nr_model.h), on an NVIDIA GPU, in a build
/// with DLSS. Linux: only with RX_VK_DLSS_NR_LINUX=1 (native NGX finds its own runtime). Looked for once a run, on a thread
/// of its own (false until it is done): a DLL put in while the game runs shows the rows at the next start
bool dlss_nr_offered();
/// The DLSS 5 model row shows (vk_menu.cpp): an RTX 50 with both files, NVIDIA's and the known FP16 one (Windows)
bool dlss_nr_model_offered();
enum DlssNrStatus { NR_WAITING, NR_ACTIVE, NR_PENDING, NR_FAILED };
DlssNrStatus dlss_nr_status();   // (the last evaluation's, for the menu: never inferred from the On row)
dlss_nr::Issue dlss_nr_check(bool refresh = false);   // (the last check's; refresh asks the recording thread to check again)
dlss_nr::Issue dlss_nr_issue();   // (why DLSS 5 does not run now, whether or not it is On)
void dlss_nr_retry();             // (checked again: the menu's DLSS 5 row turned On)
/// What the menu's DLSS 5 rows hold, for the renderer (the recording thread takes a copy each frame)
struct DlssNrControls {
    bool requested = false;
    dlss_nr::Settings model;   // (latched when the model's feature is made: a change makes it again, once it settles)
    int detail = 100, color = 100;   // (the composite's, at once: hundredths of the way to the model's picture, of its colour)
    int highlight = 20;              // (the most the model may brighten or darken a pixel, tenths of a ratio)
    int debug = 0;                   // (RX_VK_DLSS_NR_DEBUG's view for this run, never saved)
    int scale = 100;                 // (the model's working size, a percent of the picture)
    int model_file = 0;              // (the DLSS 5 model row as the run started, dlss_nr::ModelChoice: which file runs)
};
void dlss_nr_publish(const DlssNrControls& controls);
/// Lock-free numbers for the FPS counter's Dev level; owned_bytes leaves out what NVIDIA's runtime allocates itself
dlss_nr::MetricsView dlss_nr_metrics();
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
/// ((Triforce, 12-08) Whether DLSS's feature now is of its Quality mode, for the DLSS model row's text (upscaler_rows.h
/// cnn_for_vram: the K row's E under 9 GB there). False with none, and in a build without DLSS
bool dlss_feature_quality();
/// (Triforce, 11-22, the performance audit's PRESENT-36, after Source A's and Source B's) The card's video memory for the
/// DLSS model row's CNN rule (upscaler_rows.h cnn_for_vram: the K row draws with preset E under 7 GB, under 9 GB in Quality), in bytes; 0 unless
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
/// ((Triforce) Before the process exits (vk_main.cpp mkwvk_close_asked, after dlss_nr_close, which has the presents let go of
/// things): made no more, and its feature let go by the recording thread once the frames that used it are done on the GPU,
/// waited for (2 s at most, 0.5 s with no frame presented)
void dlss_fg_close();
/// Each present after dlss_fg_close (vk_temporal.cpp temporal_idle, the chain's lock held): what it made let go
void dlss_fg_let_go();

} // namespace mkwvk
