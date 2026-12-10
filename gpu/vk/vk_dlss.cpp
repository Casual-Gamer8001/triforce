// (hookshot) NVIDIA DLSS Super Resolution, one of the temporal upscaler's engines (vk_dlss.h). The frame chain it draws
// with (the scene's camera and depth, the inputs, the actor motion, the jitter, the picture into the network's output) is
// vk_temporal.cpp's; here are NGX, DLSS's feature and its evaluation.
//
// RX_VK_DLSS=0 / 1 / 2: the game's own, DLSS, DLAA over the Insert menu's Upscaler row (0 also leaves NGX's extensions
// off). DLSS's runtime (Windows: nvngx_dlss.dll; Linux: libnvidia-ngx-dlss.so.*) is looked for in RX_VK_DLSS_DIR=<folder>
// when set, the game folder's ngx folder, and %LOCALAPPDATA%\Hookshot\ngx (Linux: $XDG_DATA_HOME/hookshot/ngx): NGX takes
// the newest one it finds in them. Windows' paths are wide all the way (GetModuleFileNameW, _wgetenv), so any folder name
// works. On Linux NGX takes only ASCII paths: a folder named otherwise goes to it as /proc/self/fd/<n> (wide()), and the
// runtime itself has to be in a folder whose real path is ASCII (the log and the menu say so when it is not). The Insert
// menu's DLSS model row (opts.dlss_model, upscaler_rows.h) chooses DLSS's preset: K by default, M, L, or NVIDIA's default
// (0). RX_VK_DLSS_PRESET=<letter> (or 0) over it. RX_VK_DLSS_LOG=1: NGX's own log in ours.
//
// NVIDIA's NGX SDK is not part of Hookshot (NVIDIA's license): a local build fetches it (scripts/ngx_sdk.py) and builds with
// HOOKSHOT_NGX_SDK, which compiles this file with HOOKSHOT_NGX. Without it only the stubs at the end are here.
// NGX's core is the driver's (Windows: _nvngx.dll, which NVIDIA's loader finds in the driver's own folder; Linux:
// libnvidia-ngx.so). It is never put beside the game: a copy there would be loaded in place of the driver's.
//
// ((Triforce) DLSS 5, NVIDIA's neural rendering model (NGX feature 18, nvngx_dlssnr.dll), after the upscaler and before
// the HUD: dlss_nr_chain and what it calls, below. Off by default (the Insert menu's DLSS 5 row; RX_VK_DLSS_NR=0/1 over it
// for a run): Off with nothing of it made, the chain returns before its lock, nothing is made, read or dispatched. Its
// model is the player's file, which Triforce neither includes nor downloads: nvngx_dlssnr.dll in one of the folders above
// (runtime_dirs). RX_VK_DLSS_NR_DEBUG=1..5: a view of it for the run (its input, the model's raw output, the difference
// x20, depth, motion vectors). RX_VK_DLSS_NR_LINUX=1: the rows on Linux, the native NGX asked for it (an experiment).
// Feature 18 is NGX's Reserved18 in NVIDIA's public SDK, and the DLSSNR.* parameters are strings: the SDK's headers have
// all it needs. Their meaning comes from HypeZ85's DLSS 5 integration and the public OptiScaler DLSS-NR fork
// (github.com/Dagherbou/OptiScaler_DLSSNR, GPL-3.0); the composition (shaders/dlss_nr_composite.comp) and the rows are
// the Bloodborne PC port's (PMWork), its colour blend after RenoDX's DLSS 5 addon (clshortfuse). Nothing of NVIDIA's is
// patched: NGX loads NVIDIA's signed file itself
#include "vk_dlss.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#ifdef _WIN32
#include <winver.h>   // ((Triforce) DLSS 5: its file's version, for the log)
#else
#include <fcntl.h>   // (wide: a folder's descriptor for NGX)
#endif

#include "dlss_checks.h"
#include "dlss_nr_model.h"   // ((Triforce) DLSS 5: which file runs it, the FP16 file's check
#include "dlss_feature.h"   // ((Triforce, the upscaler audit's UPS-01) the render size the feature is made for)
#include "fps_levels.h"     // ((Triforce) DLSS 5's GPU time at the FPS counter's Dev level only)
#include "lab_ab.h"         // ((Triforce, 11-22, PRESENT-38) the lab's "dlssstrict" phases)
#include "upscaler_rows.h"
#include "vk_dump.h"        // ((Triforce) DLSS 5's output in an RX_VK_DUMP frame)
#include "vk_fsr3.h"        // ((Triforce) DLSS 5 over AMD FSR 3.1 too: fsr3_wanted, fsr3_native)
#include "vk_menu.h"
#include "vk_reactive.h"   // ((Triforce) RX_VK_REACTIVE: the reactive mask)
#include "vk_paths.h"
#include "vk_temporal.h"
#include "vk_texture.h"
#include "shaders/dlss_nr_composite_comp_spv.h"   // ((Triforce) DLSS 5's passes: tests/test_dlss_nr_shaders.py --write)
#include "shaders/dlss_nr_hdr_proxy_comp_spv.h"
#include "shaders/dlss_nr_inputs_comp_spv.h"

#ifdef HOOKSHOT_NGX
#include "nvsdk_ngx_vk.h"
#include "nvsdk_ngx_helpers.h"
#include "nvsdk_ngx_helpers_vk.h"
#include "nvsdk_ngx_helpers_dlssg_vk.h"   // ((Triforce) 12-02: DLSS frame generation through NGX, dlss_fg_frame)
#include "dlss_math.h"
#include <algorithm>
#include <cmath>
#include <deque>
#endif
#include "vk_work.h"   // (after the others: counts the commands that do GPU work, for full_barrier)

namespace mkwvk {

namespace {
int env_switch(const char* name) {   // (-1: unset)
    const char* e = getenv(name);
    return e && *e ? atoi(e) : -1;
}
}  // namespace

// (what is known of DLSS on this device: -1 not yet, else a DlssWhy. Set once the device is made and when NGX answers)
std::atomic<int> g_why{-1};
// ((Triforce) DLSS 5: the last evaluation's state and why it does not run, for the menu's DLSS 5 row; what the rows hold, for
// the recording thread (dlss_nr_publish); its numbers for the FPS counter's Dev level (nr_metrics.h))
std::atomic<DlssNrStatus> g_nr_status{NR_WAITING};
std::atomic<dlss_nr::Issue> g_nr_issue{dlss_nr::Issue::none};
namespace {
std::atomic<bool> nr_refresh{false};
std::atomic<int> nr_scale_choice{100};
std::atomic<bool> nr_resources{false};
dlss_nr::Metrics nr_metrics;
std::mutex nr_controls_mutex;
DlssNrControls nr_controls;
std::atomic<int> nr_model_choice{dlss_nr::kModelAuto};   // (the DLSS 5 model row as the run started: dlss_nr::pick)
void nr_files_begin();   // (DLSS 5's files looked for on a thread of their own: nr_files)
/// (Triforce) The upscaler that draws now, as DLSS 5 takes it (upscaler_rows.h supports_nr): AMD FSR 3.1's two, which are not
/// engines of the chain (vk_fsr3.cpp fsr3_upscale), else the chain's (temporal_mode)
int nr_upscaler_now() {
    return fsr3_wanted() ? (fsr3_native() ? (int)upscaler_rows::FSR3_AA : (int)upscaler_rows::FSR3) : temporal_mode();
}
} // namespace
void dlss_nr_publish(const DlssNrControls& controls) {
    nr_model_choice.store(controls.model_file, std::memory_order_relaxed);
    nr_files_begin();   // (the file check starts at the menu's first publish)
    std::lock_guard lock(nr_controls_mutex);
    nr_controls = controls;
    nr_controls.scale = std::clamp(controls.scale, 25, 100);
    nr_scale_choice.store(nr_controls.scale, std::memory_order_relaxed);
    nr_metrics.requested.store(controls.requested, std::memory_order_relaxed);
    nr_metrics.bypass.store(controls.debug == 1 || controls.debug >= 4, std::memory_order_relaxed);
}
dlss_nr::MetricsView dlss_nr_metrics() {
    dlss_nr::MetricsView out;
    const bool requested = nr_metrics.requested.load(std::memory_order_relaxed);
    const auto last = nr_metrics.evaluated_frame.load(std::memory_order_relaxed), now = texture_frame_no();
    const auto status = g_nr_status.load(std::memory_order_relaxed);
    out.active = requested && !nr_metrics.bypass.load(std::memory_order_relaxed) &&
        (status == NR_ACTIVE || status == NR_PENDING) && last != UINT64_MAX && now >= last && now-last <= 2 &&
        upscaler_rows::supports_nr(nr_upscaler_now()) && !dlss_nr::blocking(dlss_nr_issue());
    out.owned_bytes = nr_metrics.owned_bytes.load(std::memory_order_relaxed);
    out.timing_valid = nr_metrics.read_timing(out.gpu_ns, out.samples);
    return out;
}
int dlss_nr_scale() { return nr_scale_choice.load(std::memory_order_relaxed); }
DlssNrStatus dlss_nr_status() { return g_nr_status.load(std::memory_order_relaxed); }
dlss_nr::Issue dlss_nr_issue() { return g_nr_issue.load(std::memory_order_relaxed); }
bool dlss_nr_active() {
    // (the row On where DLSS 5 cannot run (no file, not NVIDIA, a build without DLSS: an options file from elsewhere) is not
    // On here: no lock taken for it, at the presents or at FSR 3.1's dispatch)
    return nr_resources.load(std::memory_order_relaxed) ||
           (nr_metrics.requested.load(std::memory_order_relaxed) && dlss_nr_offered());
}
namespace {
void nr_issue_set(dlss_nr::Issue issue) {
    if (g_nr_issue.exchange(issue) != issue && issue != dlss_nr::Issue::none)
        logf("vk: DLSS 5 %s: %s", issue == dlss_nr::Issue::configuration_rejected ? "notice" : "unavailable", dlss_nr::message(issue));
}
} // namespace

DlssWhy dlss_why() {
    if (!dlss_built()) return DLSS_NOT_BUILT;
    static const bool env_off = env_switch("RX_VK_DLSS") == 0;
    if (env_off) return DLSS_ENV_OFF;
    const int w = g_why.load(std::memory_order_relaxed);
    return w < 0 ? DLSS_OK : (DlssWhy)w;
}

#ifdef HOOKSHOT_NGX

namespace {

// (the process is about to exit, dlss_nr_close: DLSS 5 is made no more, and what it made is let go on the recording thread,
// once the frames that used it are done on the GPU)
std::atomic<bool> nr_closing{false};
std::atomic<uint64_t> nr_close_presents{0};   // (the frames presented since, counted by the recording thread: still drawing?)

struct Image : TemporalImage { VmaAllocation memory = nullptr; uint64_t nr_bytes = 0; };

// (Triforce) DLSS 5's GPU time, at the FPS counter's Dev level only. Query slots stay owned by deferred callbacks until the
// submission is complete; no query waits and no reuse while a GPU can still write.
struct NrTimer {
    VkDevice device = dev.device;
    VkQueryPool pool = VK_NULL_HANDLE;
    bool used[32]{};
    ~NrTimer() { if (pool) vkDestroyQueryPool(device, pool, nullptr); }
};
struct NrSpan { std::shared_ptr<NrTimer> timer; int slot = -1; };

/// NGX and DLSS's feature. The feature is used with the temporal upscaler's lock held; NGX's start (ngx_init) also from the
/// menu's thread (dlss_probe), under mu. ((Triforce) DLSS 5's state too, used under mu (dlss_nr_chain, dlss_nr_idle), the
/// chain's lock held)
struct State {
    DlssNrControls nr_controls;
    TemporalImage color, depth, motion;
    VkSampler point = VK_NULL_HANDLE;
    // DLSS 5, NVIDIA's neural rendering: after the temporal upscaler, before the HUD (dlss_nr_chain).
    std::shared_ptr<NrTimer> nr_timer;
    Image nr_output;
    Image nr_composed;
    Image nr_hdr_proxy;
    TemporalImage nr_hdr_original;
    bool nr_hdr_active = false;
    bool nr_scaled = false;
    uint32_t nr_original_w=0,nr_original_h=0;
    VkDescriptorSetLayout nr_proxy_set = VK_NULL_HANDLE;
    VkPipelineLayout nr_proxy_layout = VK_NULL_HANDLE;
    VkPipeline nr_proxy_pipe = VK_NULL_HANDLE;
    Image nr_depth, nr_motion;
    VkDescriptorSetLayout nr_inputs_set = VK_NULL_HANDLE;
    VkPipelineLayout nr_inputs_layout = VK_NULL_HANDLE;
    VkPipeline nr_inputs = VK_NULL_HANDLE;
    VkDescriptorSetLayout nr_set = VK_NULL_HANDLE;
    VkPipelineLayout nr_layout = VK_NULL_HANDLE;
    VkPipeline nr_comp = VK_NULL_HANDLE;
    int nr_last_debug = 0;
    NVSDK_NGX_Parameter* nr_params = nullptr;
    NVSDK_NGX_Handle* nr_feature = nullptr;
    std::shared_ptr<std::atomic<bool>> nr_retiring;   // (a feature let go: set once it is freed, after its last frame)
    bool nr_replacing = false, nr_restore = false;
    uint32_t nr_width = 0, nr_height = 0, nr_render_w = 0, nr_render_h = 0;
    bool nr_failed = false;
    uint64_t nr_frames = 0;
    dlss_nr::Edits nr_edits;
    dlss_nr::Settled nr_scale;   // (the model resolution row's percent, settled before the model is made at it)
    uint64_t nr_created_frame = 0;
    bool nr_requested = false, nr_running = false;
    bool nr_checked = false;
    dlss_nr::Issue nr_support = dlss_nr::Issue::none;
    std::chrono::steady_clock::time_point nr_last_check{}, nr_off_since{};
    uint64_t nr_last_eval = 0;
    std::string nr_version;
    bool nr_rejected = false;
    dlss_nr::Settings nr_rejected_value;
    // (the file DLSS 5 runs this run, chosen at its first check (nr_check_locked) and kept: the DLSS 5 model row applies after
    // a restart. fp16: the direct path, NrDirect)
    dlss_nr::Model nr_model = dlss_nr::Model::none;
    bool nr_model_known = false;

    std::mutex mu;
    bool ngx_tried = false, ngx_ok = false;
    NVSDK_NGX_Parameter* caps = nullptr;
    std::vector<std::filesystem::path> dirs;   // ((Triforce) 12-02) where NGX was told to look for its runtimes: the DLSS-G one's version
    NVSDK_NGX_Parameter* params = nullptr;
    NVSDK_NGX_Handle* feature = nullptr;
    uint32_t feature_rw = 0, feature_rh = 0, feature_ow = 0, feature_oh = 0;   // (its largest render size, its output)
    uint32_t min_rw = 0, min_rh = 0;
    // ((Triforce, 11-21, the upscaler audit's UPS-01) made for the one render size it is given (dlss_feature.h: a fixed share),
    // not for the largest of its mode's range; and whether the render size was seen changing under one output in this run
    // (the game's dynamic resolution), after which every feature is made for the range, as all were before)
    bool feature_exact = false;
    bool range_seen = false;
    unsigned feature_preset = ~0u;   // (the preset it was made with: another one from the menu makes it again)
    // ((Triforce, 12-08) the DLSS model row's value it was made for, and whether its mode is Quality: the K row's preset
    // depends on the mode with RX_VK_DLSS_CNN_VRAM=1 (upscaler_rows.h cnn_for_vram), so the row is settled, not the preset)
    unsigned feature_model = 0;
    bool feature_quality = false;
    dlss_checks::PresetSettle settle;   // ((Triforce, 11-21, PRESENT-37) the row's value, taken once it has held: dlss_checks.h)
    unsigned feature_wanted = 0;        // (the quality mode the Render resolution row asked for when it was made: ModeWanted)
    dlss_checks::PresetSettle mode_settle;   // (... taken once the row has held it, as the preset)
    bool feature_hdr = false;        // (made for linear HDR colour, NGX's IsHDR: the other kind of colour makes it again)
    uint64_t features_made = 0;      // (how many times: a feature made again in play costs a stall, so each says why)
    // (a feature not made for want of video memory: tried again from retry_frame on, kMemoryRetries times before it is given
    // up for the run. Each try stalls as a creation does, so they are 600 frames apart)
    uint64_t retry_frame = 0;
    int retries = 0;
    // ((Triforce, upstream 6770b115 #2550) the preset, output and HDR a creation failed for (not for want of video memory,
    // retried above): not tried again each frame, but once any of them changes, so the menu's DLSS rows bring DLSS back
    // without a restart. 0: none failed)
    uint64_t refused = 0;
};
State& st() {
    static State s;
    return s;
}
std::atomic<bool> feature_quality_now{false};   // ((Triforce, 12-08) State::feature_quality, for the menu's thread: dlss_feature_quality)

#ifdef _WIN32
// ((Triforce) DLSS 5's direct path, for the community FP16 file only (dlss_nr_model.h; NVIDIA's signed file goes through NGX
// as before), as the Bloodborne PC port's DLSS bridge drives it (its NrLoad, NrCreate, NrEvaluate and NrRelease; PMWork fork,
// GPL-3.0-or-later), which drives the model as the OptiScaler DLSS-NR fork (github.com/Dagherbou/OptiScaler_DLSSNR,
// GPL-3.0) found how: NVIDIA ships no public interface for it. The model's own NGX exports (NVSDK_NGX_VULKAN_Init_Ext,
// CreateFeature, EvaluateFeature and ReleaseFeature), each called through triforce_nvngx.dll_nr.dll (dlss_nr_forwarder.c:
// the model refuses a caller whose module name lacks "nvngx.dll"), with the DLSSNR.* parameters in a block NGX allocates.
// Loaded once a run (nr_direct_load), with State::mu held. Nothing of NVIDIA's checks is turned off, no Windows setting
// changed: the file is loaded as any library is
struct NrDirect {
    using Init = int(__cdecl*)(void* fn, unsigned long long app, const wchar_t* data, void* instance, void* physical,
                               void* device, const void* info, int sdk);
    using Create = int(__cdecl*)(void* fn, void* command, int feature, void* params, void** handle);
    using Evaluate = int(__cdecl*)(void* fn, void* command, void* handle, void* params, void* callback);
    using Release = int(__cdecl*)(void* fn, void* handle);
    HMODULE forwarder = nullptr, model = nullptr;
    Init init = nullptr;
    Create create = nullptr;
    Evaluate evaluate = nullptr;
    Release release = nullptr;
    void *model_init = nullptr, *model_create = nullptr, *model_evaluate = nullptr, *model_release = nullptr;
    bool tried = false;
    dlss_nr::Issue issue = dlss_nr::Issue::none;
};
NrDirect& nrd() {
    static NrDirect d;
    return d;
}
constexpr const wchar_t* kNrForwarder = L"triforce_nvngx.dll_nr.dll";   // ("nvngx.dll" in its name: the model's caller check)
/// DLSS 5 runs the FP16 file through the direct path this run
bool nr_direct() { return st().nr_model == dlss_nr::Model::fp16; }
#else
constexpr bool nr_direct() { return false; }
#endif
/// What the log says DLSS 5 runs
const char* nr_path_name() { return nr_direct() ? "the community FP16 file, direct" : "NVIDIA's file through NGX"; }

NVSDK_NGX_Resource_VK resource(const TemporalImage& im, bool write) {
    return NVSDK_NGX_Create_ImageView_Resource_VK(im.view, im.image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}, im.format,
                                                  im.width, im.height, write);
}

// ---- ((Triforce) DLSS 5: its images, NGX's feature 18, its timing, the model's run (neural_render) ----
void drop_image(Image& im) {
    if (!im.image) return;
    const Image old = im;
    temporal_later([old] {
        vkDestroyImageView(dev.device, old.view, nullptr);
        destroy_image(old.image, old.memory);
        if (old.nr_bytes) nr_metrics.owned_bytes.fetch_sub(old.nr_bytes, std::memory_order_relaxed);
    });
    im = {};
}

bool make_image(VkCommandBuffer cmd, Image& im, VkFormat format, uint32_t w, uint32_t h, VkImageUsageFlags extra = 0) {
    if (im.image && im.format == format && im.width == w && im.height == h) return true;
    drop_image(im);
    VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ic.imageType = VK_IMAGE_TYPE_2D, ic.format = format, ic.extent = {w, h, 1}, ic.mipLevels = 1, ic.arrayLayers = 1;
    ic.samples = VK_SAMPLE_COUNT_1_BIT, ic.tiling = VK_IMAGE_TILING_OPTIMAL;
    ic.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | extra;
    if (!create_image(ic, im.image, im.memory)) return im = {}, false;
    VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vc.image = im.image, vc.viewType = VK_IMAGE_VIEW_TYPE_2D, vc.format = format;
    vc.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(dev.device, &vc, nullptr, &im.view) != VK_SUCCESS) {
        destroy_image(im.image, im.memory);
        return im = {}, false;
    }
    im.format = format, im.width = w, im.height = h;
    // (every image made here is DLSS 5's: the FPS counter's NR VRAM line)
    im.nr_bytes = allocation_size(im.memory);
    nr_metrics.owned_bytes.fetch_add(im.nr_bytes, std::memory_order_relaxed);
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};   // (UNDEFINED -> GENERAL, once)
    b.srcStageMask = VK_PIPELINE_STAGE_2_NONE, b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = im.image, b.subresourceRange = vc.subresourceRange;
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.imageMemoryBarrierCount = 1, di.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &di);
    return true;
}

// NGX feature 18: the public SDK names this slot Reserved18; the driver dispatches it to nvngx_dlssnr.dll. Its number and
// the DLSSNR.* parameters come from HypeZ85's DLSS 5 integration (the file's head). All calls go through NGX's normal API,
// with the NVIDIA-signed file NGX finds; nothing is patched or injected.
dlss_nr::Issue nr_check_locked(bool refresh);
bool nr_preflight() {
    State& s = st();
    const bool refresh = nr_refresh.exchange(false, std::memory_order_relaxed);
    if (s.nr_failed && !refresh) return false;
    const auto now = std::chrono::steady_clock::now();
    if (refresh || now - s.nr_last_check >= std::chrono::seconds(1)) {
        s.nr_last_check = now;
        const auto issue = nr_check_locked(refresh);
        if (refresh && issue == dlss_nr::Issue::none) s.nr_failed = s.nr_rejected = false;
        nr_issue_set(issue == dlss_nr::Issue::none && s.nr_rejected ? dlss_nr::Issue::configuration_rejected : issue);
    }
    return !dlss_nr::blocking(dlss_nr_issue());
}

// The two back ends (NGX's, NVIDIA's signed file; the direct path, NrDirect, the FP16 file): the parameter block, the feature
// made, evaluated and let go. The direct path's feature is the model's own handle, held as an NGX one: only these take it.
// (each with the recorder's B_DIRECT boundary before the call, and its caller's note_work after: the model records into cmd)
/// A new parameter block: NGX's capability block, as before; for the direct path one NGX allocates, as the Bloodborne port's
NVSDK_NGX_Result nr_new_params(NVSDK_NGX_Parameter** params) {
    return nr_direct() ? NVSDK_NGX_VULKAN_AllocateParameters(params) : NVSDK_NGX_VULKAN_GetCapabilityParameters(params);
}
/// An integer parameter: unsigned for NGX's path, as before; signed for the direct path, as the Bloodborne port gives the FP16
/// file (its check of the OptiScaler fork's parameter slots found the signed setter on Vulkan, in every run on an RTX 5090)
void nr_set_int(NVSDK_NGX_Parameter* params, const char* key, unsigned value) {
    if (nr_direct()) NVSDK_NGX_Parameter_SetI(params, key, (int)value);
    else NVSDK_NGX_Parameter_SetUI(params, key, value);
}
NVSDK_NGX_Result nr_create_feature(VkCommandBuffer cmd, NVSDK_NGX_Parameter* params, NVSDK_NGX_Handle** feature) {
#ifdef _WIN32
    if (nr_direct()) {
        NrDirect& d = nrd();
        void* handle = nullptr;
        ::mkwvk::rec::boundary(::mkwvk::rec::B_DIRECT);   // (the model records into cmd itself, as NGX does)
        const int r = d.create(d.model_create, cmd, 18, params, &handle);
        *feature = static_cast<NVSDK_NGX_Handle*>(handle);
        return r == NVSDK_NGX_Result_Success && !handle ? NVSDK_NGX_Result_Fail : (NVSDK_NGX_Result)r;
    }
#endif
    ::mkwvk::rec::boundary(::mkwvk::rec::B_DIRECT);
    return NVSDK_NGX_VULKAN_CreateFeature(cmd, NVSDK_NGX_Feature_Reserved18, params, feature);
}
NVSDK_NGX_Result nr_evaluate_feature(VkCommandBuffer cmd, const NVSDK_NGX_Handle* feature, const NVSDK_NGX_Parameter* params) {
#ifdef _WIN32
    if (nr_direct()) {
        NrDirect& d = nrd();
        ::mkwvk::rec::boundary(::mkwvk::rec::B_DIRECT);
        return (NVSDK_NGX_Result)d.evaluate(d.model_evaluate, cmd, const_cast<NVSDK_NGX_Handle*>(feature),
                                            const_cast<NVSDK_NGX_Parameter*>(params), nullptr);
    }
#endif
    ::mkwvk::rec::boundary(::mkwvk::rec::B_DIRECT);
    return NVSDK_NGX_VULKAN_EvaluateFeature(cmd, feature, params, nullptr);
}
void nr_release_feature(NVSDK_NGX_Handle* feature) {
#ifdef _WIN32
    if (nr_direct()) {
        NrDirect& d = nrd();
        d.release(d.model_release, feature);
        return;
    }
#endif
    NVSDK_NGX_VULKAN_ReleaseFeature(feature);
}

void drop_nr() {
    nr_resources.store(false,std::memory_order_relaxed);
    State& s = st();
    s.nr_replacing = s.nr_restore = false;
    if (s.nr_feature || s.nr_params) {
        NVSDK_NGX_Handle* feature = s.nr_feature;
        NVSDK_NGX_Parameter* params = s.nr_params;
        auto retired = s.nr_retiring = std::make_shared<std::atomic<bool>>(false);
        temporal_later([feature, params, retired] {
            if (feature) nr_release_feature(feature);
            if (params) NVSDK_NGX_VULKAN_DestroyParameters(params);
            retired->store(true, std::memory_order_release);
        });
        s.nr_feature = nullptr, s.nr_params = nullptr;
    }
    drop_image(s.nr_hdr_proxy);
    s.nr_hdr_original = {};
    if (s.nr_proxy_pipe) {
        const auto p=s.nr_proxy_pipe; const auto l=s.nr_proxy_layout; const auto d=s.nr_proxy_set;
        temporal_later([p,l,d] { vkDestroyPipeline(dev.device,p,nullptr); vkDestroyPipelineLayout(dev.device,l,nullptr); vkDestroyDescriptorSetLayout(dev.device,d,nullptr); });
        s.nr_proxy_pipe=VK_NULL_HANDLE; s.nr_proxy_layout=VK_NULL_HANDLE; s.nr_proxy_set=VK_NULL_HANDLE;
    }
    s.nr_timer.reset(); // Deferred timing callbacks keep their query pool alive.
    drop_image(s.nr_output);
    drop_image(s.nr_composed);
    drop_image(s.nr_depth); drop_image(s.nr_motion);
    if (s.nr_inputs) {
        const auto p=s.nr_inputs; const auto l=s.nr_inputs_layout; const auto d=s.nr_inputs_set;
        temporal_later([p,l,d] { vkDestroyPipeline(dev.device,p,nullptr); vkDestroyPipelineLayout(dev.device,l,nullptr); vkDestroyDescriptorSetLayout(dev.device,d,nullptr); });
        s.nr_inputs=VK_NULL_HANDLE; s.nr_inputs_layout=VK_NULL_HANDLE; s.nr_inputs_set=VK_NULL_HANDLE;
    }
    if (s.nr_comp || s.nr_layout || s.nr_set || s.point) {
        const auto pipe = s.nr_comp; const auto layout = s.nr_layout; const auto set = s.nr_set; const auto sampler = s.point;
        temporal_later([pipe, layout, set, sampler] {
            if (pipe) vkDestroyPipeline(dev.device, pipe, nullptr);
            if (layout) vkDestroyPipelineLayout(dev.device, layout, nullptr);
            if (set) vkDestroyDescriptorSetLayout(dev.device, set, nullptr);
            if (sampler) vkDestroySampler(dev.device, sampler, nullptr);
        });
        s.nr_comp = VK_NULL_HANDLE; s.nr_layout = VK_NULL_HANDLE; s.nr_set = VK_NULL_HANDLE; s.point = VK_NULL_HANDLE;
    }
    s.nr_width = s.nr_height = s.nr_render_w = s.nr_render_h = 0;
    s.nr_running = false;
    g_nr_status = s.nr_failed ? NR_FAILED : NR_WAITING;
}

NrSpan nr_time_begin(VkCommandBuffer cmd) {
    // ((Triforce) the FPS counter's Dev level, fps_levels.h, as the menu has it now)
    if (!fps_levels::shows_dev(__atomic_load_n(&opts.show_fps, __ATOMIC_RELAXED)) ||
        !dev.props.limits.timestampComputeAndGraphics) return {};
    auto& timer = st().nr_timer;
    if (!timer) {
        timer = std::make_shared<NrTimer>();
        VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        info.queryType = VK_QUERY_TYPE_TIMESTAMP, info.queryCount = 64;
        if (vkCreateQueryPool(dev.device, &info, nullptr, &timer->pool) != VK_SUCCESS) {
            timer->pool = VK_NULL_HANDLE;
            return {};
        }
    }
    if (!timer->pool) return {};
    for (int slot = 0; slot < 32; ++slot) if (!timer->used[slot]) {
        timer->used[slot] = true;
        vkCmdResetQueryPool(cmd, timer->pool, slot*2, 2);
        vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, timer->pool, slot*2);
        return {timer, slot};
    }
    return {}; // GPU backlog: omit the sample rather than block or overwrite it.
}
void nr_time_end(VkCommandBuffer cmd, NrSpan span, bool success) {
    if (span.slot < 0) return;
    vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, span.timer->pool, span.slot*2+1);
    const double period = dev.props.limits.timestampPeriod;
    temporal_later([span, success, period] {
        uint64_t ticks[2]{};
        if (success && vkGetQueryPoolResults(span.timer->device, span.timer->pool, span.slot*2, 2,
                sizeof ticks, ticks, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS && ticks[1] >= ticks[0])
            nr_metrics.sample(uint64_t((ticks[1]-ticks[0])*period));
        span.timer->used[span.slot] = false;
    });
}

bool neural_render(VkCommandBuffer cmd, uint32_t width, uint32_t height, bool& reset) {
    State& s = st();
    const bool requested = s.nr_controls.requested;
    if (requested != s.nr_requested) {
        s.nr_requested = requested;
        logf("vk: DLSS 5 Neural Rendering: menu %s; evaluated frames %llu", s.nr_requested ? "On" : "Off", (unsigned long long)s.nr_frames);
        reset |= s.nr_running;   // (On or Off: the model's own history starts again; DLSS's is not touched)
    }
    if (!s.nr_requested) {
        const auto off_now = std::chrono::steady_clock::now();
        if (s.nr_off_since == std::chrono::steady_clock::time_point{}) s.nr_off_since = off_now;
        if ((s.nr_feature || s.nr_inputs || s.nr_comp) && off_now - s.nr_off_since >= std::chrono::seconds(2)) {
            logf("vk: DLSS 5: its model and images let go after two seconds Off");
            drop_nr();
        }
        s.nr_running = false;
        g_nr_status = NR_WAITING;
        return false;   // (Off for under two seconds keeps the model: On again at once)
    }
    s.nr_off_since = {};
    const auto now = std::chrono::steady_clock::now();
    if (!nr_preflight()) {
        reset |= s.nr_running;
        if (s.nr_feature) drop_nr();
        return false;
    }
    const int64_t ms_now = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    const dlss_nr::Settings wanted = s.nr_controls.model;
    const bool settled = s.nr_edits.observe(wanted, ms_now);
    if (s.nr_rejected && wanted.clamped() == s.nr_edits.applied) {
        s.nr_rejected = false;
        nr_issue_set(dlss_nr::Issue::none);
    }
    // (an edit makes the feature again once it settles (Edits), with 32 evaluations at least between; the menu's rows that
    // make it again are settled the same way)
    const bool rebuild = s.nr_feature && settled && s.nr_frames - s.nr_created_frame >= 32 &&
        (!s.nr_rejected || !(wanted.clamped() == s.nr_rejected_value));
    const bool pending = !(s.nr_edits.pending == s.nr_edits.applied);
    const auto refused = [&](const char* operation, NVSDK_NGX_Result result) {
        logf("vk: DLSS 5 Neural Rendering: %s failed (%#x); the temporal upscaler continues without NR", operation, (unsigned)result);
        s.nr_failed = true;
        nr_issue_set(result == NVSDK_NGX_Result_FAIL_OutOfGPUMemory ? dlss_nr::Issue::out_of_memory :
                     result == NVSDK_NGX_Result_FAIL_FeatureNotSupported ? dlss_nr::Issue::unsupported_gpu : dlss_nr::Issue::render_failed);
        s.nr_checked = false;
        reset = true;
        drop_nr();
        return false;
    };
    const bool dimensions = s.color.width != s.nr_width || s.color.height != s.nr_height;
    if (s.nr_retiring) {
        if (!s.nr_retiring->load(std::memory_order_acquire)) return false;
        s.nr_retiring.reset();
    }
    if (s.nr_feature && (dimensions || rebuild)) {
        // Wait for the last GPU use to retire before allocating the replacement.
        const auto old = s.nr_feature;
        const auto old_params = s.nr_params;
        auto retired = s.nr_retiring = std::make_shared<std::atomic<bool>>(false);
        s.nr_feature = nullptr, s.nr_params = nullptr;
        s.nr_replacing = true;
        s.nr_running = false;
        reset = true;
        temporal_later([old, old_params, retired] {
            if (old) nr_release_feature(old);
            if (old_params) NVSDK_NGX_VULKAN_DestroyParameters(old_params);
            retired->store(true, std::memory_order_release);
        });
        g_nr_status = NR_PENDING;
        return false;
    }
    if (!s.nr_feature || dimensions || rebuild) {
        NVSDK_NGX_Parameter* candidate_params = nullptr;
        NVSDK_NGX_Handle* candidate = nullptr;
        NVSDK_NGX_Result r = nr_new_params(&candidate_params);
        const dlss_nr::Settings controls = s.nr_restore ? s.nr_edits.applied : s.nr_edits.pending;
        const auto t0 = std::chrono::steady_clock::now();
        if (NVSDK_NGX_SUCCEED(r) && candidate_params) {
            const auto ui = [&](const char* key, unsigned value) { nr_set_int(candidate_params, key, value); };
            const auto fp = [&](const char* key, float value) { NVSDK_NGX_Parameter_SetF(candidate_params, key, value); };
            ui("DLSSNR.Enabled", 1), ui("DLSSNR.Width", s.color.width), ui("DLSSNR.Height", s.color.height);
            ui("CreationNodeMask", 1), ui("VisibilityNodeMask", 1);
            ui("DLSSNR.Hint.Render.Preset", controls.preset), ui("DLSSNR.Style", controls.style);
            ui("DLSSNR.UseAutoMask", controls.mask), ui("DLSSNR.UICorrection", controls.ui);
            if (controls.strengths) {   // (the Model strengths row's Applied; else the model keeps its own, as in Bloodborne's port)
                fp("DLSSNR.Intensity", controls.intensity/100.0f);
                fp("DLSSNR.LocalStructureStrength", controls.structure/100.0f);
                fp("DLSSNR.LocalToneStrength", controls.tone/100.0f);
                fp("DLSSNR.SkinStructureStrength", controls.skin/100.0f);
            }
            full_barrier(cmd);
            // Explicit test-only fault injection; absent in normal runs. Exercises rollback without exhausting VRAM.
            // ((Triforce) RX_VK_NR_TEST_REJECT_INTENSITY=<hundredths>, read only in a build made with -DHOOKSHOT_NR_TESTING:
            // a model made with that intensity is refused as NGX refuses one)
#ifdef HOOKSHOT_NR_TESTING
            static const int reject_intensity = env_switch("RX_VK_NR_TEST_REJECT_INTENSITY");
#else
            constexpr int reject_intensity = -1;
#endif
            if (reject_intensity >= 0 && controls.intensity == reject_intensity) {
                r = NVSDK_NGX_Result_FAIL_InvalidParameter;
            } else {
                ::mkwvk::rec::boundary(::mkwvk::rec::B_DIRECT);
                r = nr_create_feature(cmd, candidate_params, &candidate);
                note_work(cmd);   // (NGX's own commands, which vk_work.h does not see)
            }
            full_barrier(cmd);
        }
        if (NVSDK_NGX_FAILED(r) || !candidate) {
            auto retired = s.nr_retiring = std::make_shared<std::atomic<bool>>(false);
            temporal_later([candidate, candidate_params, retired] {
                if (candidate) nr_release_feature(candidate);
                if (candidate_params) NVSDK_NGX_VULKAN_DestroyParameters(candidate_params);
                retired->store(true, std::memory_order_release);
            });
            if (!s.nr_replacing || s.nr_restore) return refused("candidate feature creation", r);
            s.nr_rejected = true, s.nr_rejected_value = controls;
            s.nr_edits.applied_ms = ms_now; // Rate-limit another distinct request too.
            s.nr_restore = true;
            nr_issue_set(dlss_nr::Issue::configuration_rejected);
            reset = true;
            logf("vk: NR candidate rejected (%#x), intensity %d style %d preset %d; restoring last working settings",
                 (unsigned)r, controls.intensity, controls.style, controls.preset);
            return false;
        } else {
            s.nr_feature = candidate, s.nr_params = candidate_params;
            nr_resources.store(true,std::memory_order_relaxed);
            s.nr_width = s.color.width, s.nr_height = s.color.height;
            if (!s.nr_restore) s.nr_edits.commit(ms_now);
            s.nr_created_frame = s.nr_frames;
            if (!s.nr_restore) s.nr_rejected = false;
            nr_issue_set(s.nr_rejected ? dlss_nr::Issue::configuration_rejected : dlss_nr::Issue::none);
            s.nr_replacing = s.nr_restore = false;
            reset = true;
            const double ms = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count();
            if (controls.strengths)
                logf("vk: DLSS 5 Neural Rendering: feature created at %ux%u, style %d, preset %d, mask %d, UI %d; intensity %.2f, "
                     "structure %.2f, tone %.2f, skin %.2f (%.1f ms CPU; %s)", s.nr_width, s.nr_height, controls.style, controls.preset,
                     controls.mask, controls.ui, controls.intensity / 100.0f, controls.structure / 100.0f, controls.tone / 100.0f,
                     controls.skin / 100.0f, ms, nr_path_name());
            else
                logf("vk: DLSS 5 Neural Rendering: feature created at %ux%u, style %d, preset %d, mask %d, UI %d; the model's own "
                     "strengths (%.1f ms CPU; %s)", s.nr_width, s.nr_height, controls.style, controls.preset, controls.mask, controls.ui,
                     ms, nr_path_name());
        }
    }
    const auto ui = [&](const char* key, unsigned value) { nr_set_int(s.nr_params,key,value); };
    const auto fp = [&](const char* key, float value) { NVSDK_NGX_Parameter_SetF(s.nr_params,key,value); };
    if (!make_image(cmd, s.nr_output, VK_FORMAT_R16G16B16A16_SFLOAT, s.nr_width, s.nr_height, VK_IMAGE_USAGE_TRANSFER_SRC_BIT))
        return refused("output image creation", NVSDK_NGX_Result_Fail);
    NVSDK_NGX_Resource_VK color = resource(s.color, false), depth = resource(s.depth, false),
                          motion = resource(s.motion, false), output = resource(s.nr_output, true);
    NVSDK_NGX_Parameter_SetVoidPointer(s.nr_params, "DLSSNR.Color", &color);
    NVSDK_NGX_Parameter_SetVoidPointer(s.nr_params, "DLSSNR.Depth", &depth);
    NVSDK_NGX_Parameter_SetVoidPointer(s.nr_params, "DLSSNR.MVec", &motion);
    NVSDK_NGX_Parameter_SetVoidPointer(s.nr_params, "DLSSNR.Output", &output);
    // (the upscaler's picture, after it: no jitter, which DLSSNR has no known key for)
    const bool nr_reset = reset || !s.nr_running || width != s.nr_render_w || height != s.nr_render_h;
    ui("DLSSNR.DepthInverted", 0), ui("DLSSNR.Reset", nr_reset ? 1 : 0);
    for (const char* prefix : {"Color", "Output", "Depth", "MVec"}) {
        char key[64];
        for (const char* axis : {"BaseX", "BaseY", "Width", "Height"}) {
            snprintf(key, sizeof key, "DLSSNR.%sSubrect%s", prefix, axis);
            ui(key, !strcmp(axis, "Width") ? width : !strcmp(axis, "Height") ? height : 0);
        }
    }
    fp("DLSSNR.MVecScaleX", 1.0f), fp("DLSSNR.MVecScaleY", 1.0f);
    full_barrier(cmd);
    const NrSpan span = nr_time_begin(cmd);
    ::mkwvk::rec::boundary(::mkwvk::rec::B_DIRECT);
    const NVSDK_NGX_Result r = nr_evaluate_feature(cmd, s.nr_feature, s.nr_params);
    note_work(cmd);   // (as at its creation)
    nr_time_end(cmd, span, NVSDK_NGX_SUCCEED(r));
    full_barrier(cmd);
    if (NVSDK_NGX_FAILED(r)) return refused("evaluation", r);
    reset |= !s.nr_running;   // (the model's first evaluation after a stop: its history starts again)
    s.nr_running = true;
    s.nr_last_eval = texture_frame_no();
    nr_metrics.evaluated_frame.store(s.nr_last_eval, std::memory_order_relaxed);
    s.nr_render_w = width, s.nr_render_h = height;
    g_nr_status = pending && !rebuild && !s.nr_rejected ? NR_PENDING : NR_ACTIVE;
    if (dump_on()) {   // (RX_VK_DUMP: the model's output, made with transfer use; its input is the chain's image, made without)
        Texture result;
        result.image = s.nr_output.image, result.format = s.nr_output.format, result.width = width, result.height = height;
        dump_image(cmd, &result, 0, 0, "dlss5_output");
    }
    if (++s.nr_frames == 1 || s.nr_frames % 600 == 0)
        logf("vk: DLSS 5 Neural Rendering evaluated: %llu frames at %ux%u after the upscaler (HUD excluded)",
             (unsigned long long)s.nr_frames, width, height);
    return true;
}

void NVSDK_CONV ngx_log(const char* message, NVSDK_NGX_Logging_Level, NVSDK_NGX_Feature) {
    std::string m(message ? message : "");
    while (!m.empty() && (m.back() == '\n' || m.back() == '\r')) m.pop_back();
    logf("ngx: %s", m.c_str());
}

namespace fs = std::filesystem;
#ifdef _WIN32
/// The game folder (game_module_path's rule: bin\Triforce.exe beside image.bin is the folder above bin), from
/// GetModuleFileNameW: a folder with characters outside the ANSI code page is still the right one
fs::path game_dir() {
    std::wstring exe(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, exe.data(), (DWORD)exe.size());
    if (!n || n >= exe.size()) return {};
    exe.resize(n);
    fs::path dir = fs::path(exe).parent_path();
    if (!_wcsicmp(dir.filename().c_str(), L"bin") && GetFileAttributesW((dir.parent_path() / L"image.bin").c_str()) != INVALID_FILE_ATTRIBUTES)
        dir = dir.parent_path();
    return dir;
}
/// An environment variable as a path (_wgetenv: not through the ANSI code page); empty when unset
fs::path env_path(const wchar_t* name) {
    const wchar_t* e = _wgetenv(name);
    return e && *e ? fs::path(e) : fs::path();
}
/// A path for our log (UTF-8)
std::string shown(const fs::path& p) {
    const std::wstring& w = p.native();
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}
/// A path for NGX, which takes wide strings: Windows' own
std::wstring wide(const fs::path& p) { return p.native(); }
#else
fs::path game_dir() {
    char exe[MAX_PATH];
    const DWORD n = game_module_path(exe, MAX_PATH);
    return fs::path(std::string(exe, n)).parent_path();
}
fs::path env_path(const char* name) {
    const char* e = getenv(name);
    return e && *e ? fs::path(e) : fs::path();
}
std::string shown(const fs::path& p) { return p.native(); }
/// A path for NGX, which takes wide strings. NGX's Linux library turns them back into bytes in the "C" locale
/// (WStrToUTF8Str: newlocale(LC_ALL, "C") and wcsrtombs), which fails on any character past ASCII, and the path comes out
/// empty. Before, each byte was also widened alone ("CafÃ©"). So a folder whose path is not all ASCII goes to NGX as
/// /proc/self/fd/<n>, the folder opened and kept open for the process's life: an ASCII name for the same folder, nothing
/// made on the disk. NGX writes its own files (the data path) and finds the runtime through it; the driver's part then
/// loads the runtime by its real path (realpath), which has to be ASCII too: ngx_init says so when that is all there is.
/// When the folder cannot be opened (not there), its path decoded from UTF-8 (dlss_checks.h, not through the locale; bytes
/// that are not UTF-8 become U+FFFD), for an NGX that takes it. Each such folder is said in the log
std::wstring wide(const fs::path& p) {
    const std::string& s = p.native();
    if (dlss_checks::ascii(s)) return std::wstring(s.begin(), s.end());
    if (const int fd = open(s.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC); fd >= 0) {
        const std::string alias = "/proc/self/fd/" + std::to_string(fd);
        logf("vk: NVIDIA DLSS: %s is not all ASCII, which NGX's Linux library does not take: given to it as %s", s.c_str(),
             alias.c_str());
        return std::wstring(alias.begin(), alias.end());
    }
    bool bad = false;
    std::wstring w = dlss_checks::utf8_to_wide(s, &bad);
    logf("vk: NVIDIA DLSS: %s is not all ASCII and could not be opened: given to NGX as it is%s", s.c_str(),
         bad ? " (not UTF-8: U+FFFD for its bad bytes)" : "");
    return w;
}
#endif

#ifdef _WIN32
constexpr const char* kRuntime = "nvngx_dlss.dll";   // (DLSS's runtime, as scripts/ngx_sdk.py fetches it)
constexpr const fs::path::value_type* kRuntimeName = L"nvngx_dlss.dll";
#else
constexpr const char* kRuntime = "libnvidia-ngx-dlss.so";
constexpr const fs::path::value_type* kRuntimeName = "libnvidia-ngx-dlss.so";
#endif

/// (Triforce) Whether DLSS's runtime is a file in one of the folders: kRuntime itself (Windows: in any case), or on Linux with a
/// version after it (.310.9.16), not a name that only starts so (a backup). *loadable: in one NGX can load it from (Linux: by its
/// real path, ASCII only, wide()). A folder that cannot be read through holds what was read of it
bool runtime_there(const std::vector<fs::path>& dirs, bool* loadable) {
    const auto named = [](const fs::path::string_type& n) {
#ifdef _WIN32
        return _wcsicmp(n.c_str(), kRuntimeName) == 0;
#else
        const std::string name = kRuntimeName;
        if (n.rfind(name, 0) != 0) return false;
        bool digit = true;   // (each part of the version has a digit)
        for (size_t i = name.size(); i < n.size(); i++) {
            const bool dot = n[i] == '.';
            if (dot ? !digit : i == name.size() || n[i] < '0' || n[i] > '9') return false;
            digit = !dot;
        }
        return digit;
#endif
    };
    bool there = false;
    for (const auto& d : dirs) {
        // (increment's error, not the throwing ++: a folder lost while it is read must not end the game)
        std::error_code ec;
        for (fs::directory_iterator f(d, ec), end; !ec && f != end; f.increment(ec)) {
            std::error_code kind;
            if (!named(f->path().filename().native()) || !f->is_regular_file(kind)) continue;
            there = true;
#ifdef _WIN32
            *loadable = true;
#else
            std::error_code real;
            *loadable |= dlss_checks::ascii(fs::canonical(f->path(), real).native()) && !real;
#endif
        }
    }
    return there;
}

/// Where DLSS's runtime (kRuntime) is looked for (NGX takes the newest it finds), in this order: RX_VK_DLSS_DIR, the game's
/// ngx folder, LOCALAPPDATA's Hookshot/ngx (Linux: $XDG_DATA_HOME/hookshot/ngx, else ~/.local/share/hookshot/ngx).
/// ((Triforce) DLSS 5's file is looked for in the same folders: nr_runtime)
std::vector<fs::path> runtime_dirs(const fs::path& game) {
    std::vector<fs::path> dirs;
#ifdef _WIN32
    if (fs::path e = env_path(L"RX_VK_DLSS_DIR"); !e.empty()) dirs.push_back(e);
    dirs.push_back(game / L"ngx");
    if (fs::path l = env_path(L"LOCALAPPDATA"); !l.empty()) dirs.push_back(l / L"Hookshot" / L"ngx");
#else
    if (fs::path e = env_path("RX_VK_DLSS_DIR"); !e.empty()) dirs.push_back(e);
    dirs.push_back(game / "ngx");
    if (fs::path x = env_path("XDG_DATA_HOME"); !x.empty()) dirs.push_back(x / "hookshot" / "ngx");
    else if (fs::path h = env_path("HOME"); !h.empty()) dirs.push_back(h / ".local" / "share" / "hookshot" / "ngx");
#endif
    return dirs;
}

/// NGX on this device, once: false when DLSS cannot run here (the reason logged). With State::mu held ((Triforce) DLSS 5's
/// check asks it under the lock it holds already: nr_check_locked)
bool ngx_init_locked() {
    State& s = st();
    if (s.ngx_tried) return s.ngx_ok;
    s.ngx_tried = true;
    // (the game folder or nothing: an empty one made "ngx" relative, and NGX looked for its runtime in the current folder)
    const fs::path game = game_dir();
    if (game.empty() || game.is_relative()) {
        logf("vk: NVIDIA DLSS: the game's folder could not be found: no DLSS");
        g_why = DLSS_NO_RUNTIME;
        return false;
    }
    // where DLSS's runtime (kRuntime) is looked for (NGX takes the newest it finds), and its own files go
    const std::vector<fs::path> dirs = runtime_dirs(game);
    s.dirs = dirs;
    std::vector<std::wstring> wdirs;
    for (const auto& d : dirs) wdirs.push_back(wide(d));
    std::vector<const wchar_t*> paths;
    for (const auto& d : wdirs) paths.push_back(d.c_str());
    const fs::path data = game / "ngx";
    std::error_code made;   // (not the throwing overload: a folder that cannot be made, read-only or so, must not end the game)
    fs::create_directories(data, made);   // (NGX's logs and its own files: the game folder's, not /usr/share)
    const std::wstring wdata = wide(data);
    NVSDK_NGX_FeatureCommonInfo info{};
    info.PathListInfo.Path = paths.data();
    info.PathListInfo.Length = (unsigned)paths.size();
    static const bool verbose = env_switch("RX_VK_DLSS_LOG") > 0;
    info.LoggingInfo.LoggingCallback = verbose ? ngx_log : nullptr;
    info.LoggingInfo.MinimumLoggingLevel = verbose ? NVSDK_NGX_LOGGING_LEVEL_ON : NVSDK_NGX_LOGGING_LEVEL_OFF;
    // (NGX also writes its own log files into the data folder; with RX_VK_DLSS_LOG=1 its lines go to ours instead)
    info.LoggingInfo.DisableOtherLoggingSinks = verbose;
    // (a project id of Hookshot's own: NGX wants one with the custom engine type, any GUID)
    NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_Init_with_ProjectID("7b2f5d0c-6a1e-4c39-9f84-3d5e2a1b0c96", NVSDK_NGX_ENGINE_TYPE_CUSTOM,
                                                              "1.0", wdata.c_str(), dev.instance, dev.physical, dev.device,
                                                              instance_proc(), vkGetDeviceProcAddr, &info);
    // ((Triforce) for the menu: the GPU is the reason only where NGX says the system does not support it. An RTX 3080 whose NGX
    // answered 0xbad00002 (a platform error: "NGXGetPath failed to obtain path to models") was told it needs an RTX GPU)
    std::string where;
    for (const auto& d : dirs) where += (where.empty() ? "" : ", ") + shown(d);
    bool loadable = false;
    if (NVSDK_NGX_FAILED(r)) {
        const bool runtime = runtime_there(dirs, &loadable);
        g_why = r == NVSDK_NGX_Result_FAIL_FeatureNotSupported ? DLSS_NEEDS_RTX
              : r == NVSDK_NGX_Result_FAIL_OutOfDate         ? DLSS_NEEDS_DRIVER
              : !runtime                                     ? DLSS_NO_RUNTIME
                                                             : DLSS_NOT_STARTED;
        logf("vk: NVIDIA DLSS: NGX did not start (%#x): %s (%s in %s)", (unsigned)r,
             g_why == DLSS_NEEDS_RTX ? "this GPU or its driver does not support it"
             : g_why == DLSS_NEEDS_DRIVER ? "it needs a newer driver" : "not said to be the GPU",
             runtime ? kRuntime : "no runtime", where.c_str());
        return false;
    }
    r = NVSDK_NGX_VULKAN_GetCapabilityParameters(&s.caps);
    if (NVSDK_NGX_FAILED(r) || !s.caps) {
        g_why = runtime_there(dirs, &loadable) ? DLSS_NOT_STARTED : DLSS_NO_RUNTIME;
        logf("vk: NVIDIA DLSS: NGX has no capabilities for this device (%#x; %s in %s)", (unsigned)r,
             g_why == DLSS_NO_RUNTIME ? "no runtime" : kRuntime, where.c_str());
        return false;
    }
    // (NGX's C functions, not NVSDK_NGX_Parameter's virtual ones: its object comes from NVIDIA's MSVC-built library, whose
    // vtable order is not the Itanium ABI's that llvm-mingw calls with. The overloads only lined up by luck)
    int available = 0, needs_driver = 0;
    unsigned major = 0, minor = 0;
    NVSDK_NGX_Parameter_GetI(s.caps, NVSDK_NGX_Parameter_SuperSampling_Available, &available);
    NVSDK_NGX_Parameter_GetI(s.caps, NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &needs_driver);
    NVSDK_NGX_Parameter_GetUI(s.caps, NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMajor, &major);
    NVSDK_NGX_Parameter_GetUI(s.caps, NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMinor, &minor);
    if (!available) {
        // (for the menu: a runtime found in none of the folders is the likely reason; with one there, the GPU (a GTX))
        int init = 0;
        NVSDK_NGX_Parameter_GetI(s.caps, NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult, &init);
        // (Linux: NGX loads the runtime by its real path, ASCII only (wide()): one only in folders named otherwise is not
        // loaded, FeatureInitResult 0xbad00004, though the GPU runs DLSS)
        const bool runtime = runtime_there(dirs, &loadable);
        // ((Triforce) the runtime there and loadable, but NGX did not load it (0xbad00004, feature not found): not the GPU)
        const bool not_found = (unsigned)init == (unsigned)NVSDK_NGX_Result_FAIL_FeatureNotFound;
        if (needs_driver) logf("vk: NVIDIA DLSS: needs NVIDIA's driver %u.%u or newer", major, minor);
        else if (!runtime) logf("vk: NVIDIA DLSS: not available: no %s in %s (scripts/ngx_sdk.py fetches it)", kRuntime, where.c_str());
        else if (!loadable)
            logf("vk: NVIDIA DLSS: not available: %s is only in folders whose path is not all ASCII (%s), and NVIDIA's NGX on "
                 "Linux loads it only from one that is: put it in $XDG_DATA_HOME/hookshot/ngx, or RX_VK_DLSS_DIR=<an ASCII folder>",
                 kRuntime, where.c_str());
        else if (not_found)
            logf("vk: NVIDIA DLSS: not available: NGX did not load %s (%#x, feature not found), though it is in %s", kRuntime,
                 (unsigned)init, where.c_str());
        else logf("vk: NVIDIA DLSS: not available on this GPU (%#x): DLSS needs an NVIDIA RTX GPU", (unsigned)init);
        g_why = needs_driver ? DLSS_NEEDS_DRIVER : !runtime ? DLSS_NO_RUNTIME : !loadable ? DLSS_RUNTIME_NOT_ASCII
              : not_found ? DLSS_NOT_STARTED : DLSS_NEEDS_RTX;
        return false;
    }
    if (const NVSDK_NGX_Result ar = NVSDK_NGX_VULKAN_AllocateParameters(&s.params); NVSDK_NGX_FAILED(ar) || !s.params) {
        // (a reason of its own: left unset, dlss_why went on saying DLSS could be chosen, with the engine off for the run)
        logf("vk: NVIDIA DLSS: NGX gave no parameters (%#x): no DLSS", (unsigned)ar);
        s.params = nullptr;
        g_why = DLSS_NGX_FAILED;
        return false;
    }
    logf("vk: NVIDIA DLSS: NGX started (DLSS's runtime: the newest %s in %s)", kRuntime, where.c_str());
    s.ngx_ok = true;
    g_why = DLSS_OK;
    return true;
}

bool ngx_init() {
    std::lock_guard lock(st().mu);
    return ngx_init_locked();
}

/// ((Triforce) DLSS 5) NVIDIA's DLSS 5 model, nvngx_dlssnr.dll: the first of the folders NGX searches for DLSS's runtime
/// (runtime_dirs) that holds it as a file with something in it; empty when none does. Triforce neither includes nor
/// downloads it: the player puts it there. NGX loads it itself (feature 18), only signed by NVIDIA: this says only whether
/// it is there
[[maybe_unused]] fs::path nr_runtime() {
#ifdef _WIN32
    const fs::path game = game_dir();
    if (game.empty() || game.is_relative()) return {};
    for (const fs::path& d : runtime_dirs(game)) {
        std::error_code ec;
        const fs::path p = d / L"nvngx_dlssnr.dll";
        if (fs::is_regular_file(p, ec) && !ec && fs::file_size(p, ec) > 0 && !ec) return p;
    }
#endif
    return {};
}
#ifdef _WIN32
/// The community FP16 DLSS 5 file (dlss_nr_model.h): the first <folder>\fp16\nvngx_dlssnr.dll of the folders NGX searches
/// (runtime_dirs) that is one Triforce runs (kFp16Known: its size, then its SHA-256); empty when none is. Hashed as it is
/// read, through a handle that lets no one write, rename or delete the file while the game runs: the handle stays open for
/// the run (*held), and the file loaded later is that handle's (nr_direct_load). Another file is said in the log and not used
fs::path nr_fp16_runtime(HANDLE* held = nullptr) {
    const fs::path game = game_dir();
    if (game.empty() || game.is_relative()) return {};
    std::vector<uint8_t> buffer;
    for (const fs::path& d : runtime_dirs(game)) {
        std::error_code ec;
        const fs::path p = d / L"fp16" / L"nvngx_dlssnr.dll";
        if (!fs::is_regular_file(p, ec) || ec) continue;
        const uint64_t size = fs::file_size(p, ec);
        if (ec || size == 0) continue;
        if (!dlss_nr::fp16_size_known(size)) {   // (not even read: a large wrong file would cost a long hash)
            logf("vk: DLSS 5: %s is not the known FP16 file (%llu bytes): not used", shown(p).c_str(), (unsigned long long)size);
            continue;
        }
        const HANDLE file = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                        FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            const DWORD error = GetLastError();
            logf("vk: DLSS 5: %s could not be read (Windows error %lu): not used", shown(p).c_str(), error);
            continue;
        }
        buffer.resize(4u << 20);
        dlss_nr::Sha256 sha;
        DWORD got = 0;
        BOOL read = FALSE;
        while ((read = ReadFile(file, buffer.data(), (DWORD)buffer.size(), &got, nullptr)) && got) sha.update(buffer.data(), got);
        const std::string hex = read ? sha.hex() : std::string();
        if (read && dlss_nr::fp16_known(hex)) {
            logf("vk: DLSS 5: the community FP16 nvngx_dlssnr.dll found in %s (SHA-256 %.16s..., the known file)",
                 shown(p.parent_path()).c_str(), hex.c_str());
            if (held) *held = file;   // (open for the run: see above)
            else CloseHandle(file);
            return p;
        }
        CloseHandle(file);
        if (read)
            logf("vk: DLSS 5: %s is not the known FP16 file (SHA-256 %.16s...): not used", shown(p).c_str(), hex.c_str());
        else
            logf("vk: DLSS 5: %s could not be read to its end: not used", shown(p).c_str());
    }
    return {};
}
/// DLSS 5's files: NVIDIA's (nr_runtime) and the known FP16 one (nr_fp16_runtime), with the handle that holds it
struct NrFiles {
    fs::path nvidia, fp16;
    HANDLE fp16_held = INVALID_HANDLE_VALUE;
};
/// DLSS 5's files, looked for once a run on a thread of their own, started at the menu's first publish (dlss_nr_publish): the
/// FP16 file's hash reads all of its 276 MB (about 0.6 s on a Ryzen 7 9800X3D). The recording thread does not wait for it
/// (nr_check_locked: Issue::checking_files until it is done); the menu shows the rows once it finishes. A file put in while
/// the game runs counts at the next start. (Never destroyed: at the process's end its thread may be gone, and a future's
/// last owner would wait for it)
std::shared_future<NrFiles>& nr_files_future() {
    static auto* files = new std::shared_future<NrFiles>(std::async(std::launch::async, [] {
        NrFiles f;
        f.nvidia = nr_runtime();
        f.fp16 = nr_fp16_runtime(&f.fp16_held);
        return f;
    }).share());
    return *files;
}
void nr_files_begin() { (void)nr_files_future(); }
const NrFiles& nr_files() { return nr_files_future().get(); }
bool nr_files_ready() { return nr_files_future().wait_for(std::chrono::seconds(0)) == std::future_status::ready; }
/// An RTX 50 (Blackwell): NVIDIA's FP8 model runs there alone (dlss_nr_model.h nvidia_blackwell)
bool nr_rtx50() { return dlss_nr::nvidia_blackwell(dev.props.vendorID, dev.props.deviceID, dev.props.deviceName); }
/// Which file runs DLSS 5 (dlss_nr_model.h pick): the files found, an RTX 50 or not, the DLSS 5 model row as the run started
/// (an RX_VK_DLSS_NR_MODEL over it)
dlss_nr::Model nr_model_now() {
    const NrFiles& f = nr_files();
    return dlss_nr::pick(nr_rtx50(), {!f.nvidia.empty(), !f.fp16.empty()}, nr_model_choice.load(std::memory_order_relaxed));
}

/// The folder of this module, triforce_vk.dll (the forwarder is linked beside it: nx2/build.py link_nr_forwarder, and the game
/// folder's nx2/make_game.py BESIDE); empty when Windows does not say
fs::path nr_module_dir() {
    static const int marker = 0;
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&marker), &self))
        return {};
    std::wstring path(32768, L'\0');
    const DWORD n = GetModuleFileNameW(self, path.data(), (DWORD)path.size());
    if (!n || n >= path.size()) return {};
    path.resize(n);
    return fs::path(path).parent_path();
}
/// The file an open handle is, as a path with every link and junction in it resolved (\\?\ taken off a drive path); empty
/// when Windows does not say
fs::path nr_final_path(HANDLE file) {
    std::wstring path(32768, L'\0');
    const DWORD n = GetFinalPathNameByHandleW(file, path.data(), (DWORD)path.size(), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (!n || n >= path.size()) return {};
    path.resize(n);
    if (path.rfind(L"\\\\?\\", 0) == 0 && path.size() > 6 && path[5] == L':') path.erase(0, 4);
    return fs::path(path);
}
/// Two handles are the same file (its volume and its index there)
bool nr_same_file(HANDLE a, HANDLE b) {
    BY_HANDLE_FILE_INFORMATION x{}, y{};
    return GetFileInformationByHandle(a, &x) && GetFileInformationByHandle(b, &y) &&
           x.dwVolumeSerialNumber == y.dwVolumeSerialNumber && x.nFileIndexHigh == y.nFileIndexHigh &&
           x.nFileIndexLow == y.nFileIndexLow;
}
/// The file a module was loaded from is the file this handle holds
bool nr_module_is(HMODULE module, HANDLE held) {
    std::wstring path(32768, L'\0');
    const DWORD n = GetModuleFileNameW(module, path.data(), (DWORD)path.size());
    if (!n || n >= path.size()) return false;
    path.resize(n);
    const HANDLE loaded = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, 0, nullptr);
    if (loaded == INVALID_HANDLE_VALUE) return false;
    const bool same = nr_same_file(loaded, held);
    CloseHandle(loaded);
    return same;
}
/// NGX's API version the model is started with: 1.5.0, as the Bloodborne port gives it (pinned, not the SDK the build has)
constexpr int kNrSdkVersion = 0x15;

// (with State::mu held, NGX started) The direct path for the FP16 file, once a run: the forwarder beside this module, the
// model, its four exports, then the model's own start on this device. Issue::none when it runs; what failed is in the log,
// and the model is not tried again until the next start. What was loaded before the model's start is let go on a failure
dlss_nr::Issue nr_direct_load(const NrFiles& files) {
    using dlss_nr::Issue;
    NrDirect& d = nrd();
    if (d.tried) return d.issue;
    d.tried = true;
    const auto fail = [&](Issue issue, const std::string& why) {
        logf("vk: DLSS 5 (FP16): %s", why.c_str());
        if (d.model) FreeLibrary(d.model);
        if (d.forwarder) FreeLibrary(d.forwarder);
        d = NrDirect{};
        d.tried = true;
        return d.issue = issue;
    };
    const fs::path dir = nr_module_dir();
    const fs::path forwarder = dir / kNrForwarder;
    d.forwarder = dir.empty() ? nullptr : LoadLibraryExW(forwarder.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!d.forwarder) {
        const DWORD error = GetLastError();
        return fail(Issue::fp16_forwarder, "triforce_nvngx.dll_nr.dll is not in " + shown(dir) + " (Windows error " +
                                               std::to_string(error) + "): the build makes it beside triforce_vk.dll");
    }
    d.init = reinterpret_cast<NrDirect::Init>(reinterpret_cast<void*>(GetProcAddress(d.forwarder, "triforce_nr_init")));
    d.create = reinterpret_cast<NrDirect::Create>(reinterpret_cast<void*>(GetProcAddress(d.forwarder, "triforce_nr_create")));
    d.evaluate = reinterpret_cast<NrDirect::Evaluate>(reinterpret_cast<void*>(GetProcAddress(d.forwarder, "triforce_nr_evaluate")));
    d.release = reinterpret_cast<NrDirect::Release>(reinterpret_cast<void*>(GetProcAddress(d.forwarder, "triforce_nr_release")));
    if (!d.init || !d.create || !d.evaluate || !d.release)
        return fail(Issue::fp16_forwarder, "triforce_nvngx.dll_nr.dll lacks its calls: it is from another build");
    // (the file the hash read, by the handle that has held it since: its links and junctions resolved then, so the path
    // cannot now lead to another file)
    const fs::path file = files.fp16_held == INVALID_HANDLE_VALUE ? fs::path() : nr_final_path(files.fp16_held);
    if (file.empty()) return fail(Issue::fp16_failed, "the FP16 file checked at the start has no path now");
    // (beside it, the model's own libraries: LOAD_WITH_ALTERED_SEARCH_PATH looks for them in its folder first)
    d.model = LoadLibraryExW(file.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!d.model) {
        const DWORD error = GetLastError();
        return fail(Issue::fp16_failed, "Windows would not load " + shown(file) + " (Windows error " + std::to_string(error) + ")");
    }
    // (the file checked, not NVIDIA's of the same name that NGX may have loaded already)
    if (!nr_module_is(d.model, files.fp16_held))
        return fail(Issue::fp16_failed, "Windows gave another nvngx_dlssnr.dll for " + shown(file) + ": not the file checked");
    d.model_init = reinterpret_cast<void*>(GetProcAddress(d.model, "NVSDK_NGX_VULKAN_Init_Ext"));
    d.model_create = reinterpret_cast<void*>(GetProcAddress(d.model, "NVSDK_NGX_VULKAN_CreateFeature"));
    d.model_evaluate = reinterpret_cast<void*>(GetProcAddress(d.model, "NVSDK_NGX_VULKAN_EvaluateFeature"));
    d.model_release = reinterpret_cast<void*>(GetProcAddress(d.model, "NVSDK_NGX_VULKAN_ReleaseFeature"));
    if (!d.model_init || !d.model_create || !d.model_evaluate || !d.model_release)
        return fail(Issue::fp16_failed, shown(file) + " has no Vulkan entry points");
    // (application id 0, NGX's data folder, the device, no feature info, NGX's API version: as the Bloodborne port starts it)
    const std::wstring data = wide(game_dir() / "ngx");
    const int r = d.init(d.model_init, 0, data.c_str(), (void*)dev.instance, (void*)dev.physical, (void*)dev.device, nullptr,
                         kNrSdkVersion);
    if (r != NVSDK_NGX_Result_Success) {   // (kept loaded: a model that began to start is not unloaded under it)
        char text[96];
        snprintf(text, sizeof text, "the model would not start on this GPU (%#x)", (unsigned)r);
        logf("vk: DLSS 5 (FP16): %s", text);
        return d.issue = Issue::fp16_failed;
    }
    logf("vk: DLSS 5 (FP16): the community FP16 model started, through triforce_nvngx.dll_nr.dll");
    return d.issue = Issue::none;
}
#else
void nr_files_begin() {}
#endif

// (with State::mu held) Why DLSS 5 cannot run now, Issue::none when it can: its model found, then NGX's answer
dlss_nr::Issue nr_check_locked(bool refresh) {
    using dlss_nr::Issue;
    State& s = st();
    dlss_nr::Requirements requirements;
#ifdef _WIN32
    // (the FP16 file's hash may still run at the start: not waited for here, with State::mu held; asked again each second)
    if (!s.nr_model_known && !nr_files_ready()) return Issue::checking_files;
    if (!s.nr_model_known) {   // (once a run, at the first check: the DLSS 5 model row applies after a restart)
        s.nr_model = nr_model_now(), s.nr_model_known = true;
        if (s.nr_model != dlss_nr::Model::none && dev.props.vendorID == 0x10de) logf("vk: DLSS 5 runs %s", nr_path_name());
    }
    const fs::path& runtime = s.nr_model == dlss_nr::Model::fp16 ? nr_files().fp16 : nr_files().nvidia;
    requirements.runtime = !runtime.empty();
#elif defined(__linux__)
    static const bool experimental = env_switch("RX_VK_DLSS_NR_LINUX") > 0;
    if (const auto issue = dlss_nr::linux_gate(experimental); issue != Issue::none) return issue;
    // Native NGX owns Linux feature discovery/loading through its existing search paths.
    // Do not guess a private .so filename, dlopen a PE DLL, or use a compatibility layer.
    // A successful DLSSNR.Available query below is mandatory before CreateFeature(18).
#else
    return Issue::platform;
#endif
    requirements.nvidia = dev.props.vendorID == 0x10de;
    requirements.upscaler = upscaler_rows::supports_nr(nr_upscaler_now());
    switch (dlss_why()) {
    case DLSS_NOT_BUILT: requirements.upstream = Issue::not_built; break;
    case DLSS_ENV_OFF: requirements.upstream = Issue::disabled; break;
    case DLSS_NEEDS_RTX: requirements.upstream = Issue::unsupported_gpu; break;
    case DLSS_NEEDS_DRIVER: requirements.upstream = Issue::needs_driver; break;
    case DLSS_NO_RUNTIME: requirements.upstream = Issue::missing_dlss_runtime; break;
    case DLSS_RUNTIME_NOT_ASCII: requirements.upstream = Issue::runtime_path; break;
    default: break;   // ((Triforce) DLSS_NGX_FAILED, DLSS_NOT_STARTED: NGX's own answer below says)
    }
    if (const Issue issue = dlss_nr::prerequisite(requirements); issue != Issue::none) return issue;
    if (refresh || s.nr_version.empty()) {
        s.nr_version = "unknown";
#ifdef _WIN32
        // (version.dll from System32 alone, not a file of that name beside the game)
        const HMODULE version = LoadLibraryExW(L"version.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        using Size = DWORD(WINAPI*)(LPCWSTR, LPDWORD);
        using Info = BOOL(WINAPI*)(LPCWSTR, DWORD, DWORD, LPVOID);
        using Query = BOOL(WINAPI*)(LPCVOID, LPCWSTR, LPVOID*, PUINT);
        const auto size = version ? (Size)(void*)GetProcAddress(version, "GetFileVersionInfoSizeW") : nullptr;
        const auto info = version ? (Info)(void*)GetProcAddress(version, "GetFileVersionInfoW") : nullptr;
        const auto query = version ? (Query)(void*)GetProcAddress(version, "VerQueryValueW") : nullptr;
        DWORD unused = 0, bytes = size ? size(runtime.c_str(), &unused) : 0;
        if (info && query && bytes && bytes < 16*1024*1024) {
            std::vector<uint8_t> data(bytes);
            VS_FIXEDFILEINFO* value = nullptr; UINT length = 0;
            if (info(runtime.c_str(), 0, bytes, data.data()) && query(data.data(), L"\\", (void**)&value, &length) &&
                length >= sizeof(VS_FIXEDFILEINFO)) {
                char text[48];
                snprintf(text, sizeof text, "%u.%u.%u.%u", HIWORD(value->dwFileVersionMS), LOWORD(value->dwFileVersionMS),
                         HIWORD(value->dwFileVersionLS), LOWORD(value->dwFileVersionLS));
                s.nr_version = text;
            }
        }
        if (version) FreeLibrary(version);
#elif defined(__linux__)
        s.nr_version = "native NGX (unreported)";
#endif
    }
    if (!dev.device) return Issue::unavailable;
    if (!ngx_init_locked()) {
        switch (dlss_why()) {
        case DLSS_NEEDS_RTX: return Issue::unsupported_gpu;
        case DLSS_NEEDS_DRIVER: return Issue::needs_driver;
        case DLSS_NO_RUNTIME: return Issue::missing_dlss_runtime;
        default: return Issue::unavailable;
        }
    }
    if (s.nr_checked && !refresh) return s.nr_support;
#ifdef _WIN32
    if (nr_direct()) {   // (NGX is not asked: it refuses this file. The model's own start answers, once a run)
        s.nr_support = nr_direct_load(nr_files());
        s.nr_checked = true;
        logf("vk: DLSS 5 preflight: the community FP16 nvngx_dlssnr.dll %s, direct: %s", s.nr_version.c_str(),
             s.nr_support == Issue::none ? "ready" : dlss_nr::message(s.nr_support));
        return s.nr_support;
    }
#endif
    NVSDK_NGX_Parameter* caps = nullptr;
    const NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_GetCapabilityParameters(&caps);
    int available = 0, init = 0, needs_driver = 0;
    NVSDK_NGX_Result queried = NVSDK_NGX_Result_Fail;
    if (NVSDK_NGX_SUCCEED(r) && caps) {
        queried = NVSDK_NGX_Parameter_GetI(caps, "DLSSNR.Available", &available);
        NVSDK_NGX_Parameter_GetI(caps, "DLSSNR.FeatureInitResult", &init);
        // Optional key: older NR runtimes need not supply it; missing does not mean a driver failure.
        NVSDK_NGX_Parameter_GetI(caps, "DLSSNR.NeedsUpdatedDriver", &needs_driver);
    }
#if defined(__linux__) && !defined(_WIN32)
    s.nr_support = dlss_nr::linux_capability(NVSDK_NGX_SUCCEED(queried), available != 0,
                                      (unsigned)init == (unsigned)NVSDK_NGX_Result_FAIL_FeatureNotSupported, needs_driver != 0);
#else
    s.nr_support = dlss_nr::capability(NVSDK_NGX_SUCCEED(queried), available != 0,
                                      (unsigned)init == (unsigned)NVSDK_NGX_Result_FAIL_FeatureNotSupported, needs_driver != 0);
#endif
    s.nr_checked = true;
    logf("vk: DLSS 5 preflight: nvngx_dlssnr.dll %s; available %d, init %#x, query %#x, driver update %d: %s", s.nr_version.c_str(),
         available, (unsigned)init, (unsigned)queried, needs_driver, s.nr_support == Issue::none ? "ready" : dlss_nr::message(s.nr_support));
    if (caps) NVSDK_NGX_VULKAN_DestroyParameters(caps);
    return s.nr_support;
}

/// One compute pipeline with push descriptors; what it made is destroyed again when a step fails
bool make_pipeline(const uint32_t* code, size_t size, const VkDescriptorType* types, uint32_t n, uint32_t push,
                   VkDescriptorSetLayout& set, VkPipelineLayout& layout, VkPipeline& pipe) {
    const auto undo = [&] {
        if (layout) vkDestroyPipelineLayout(dev.device, layout, nullptr);
        if (set) vkDestroyDescriptorSetLayout(dev.device, set, nullptr);
        set = VK_NULL_HANDLE, layout = VK_NULL_HANDLE, pipe = VK_NULL_HANDLE;
        return false;
    };
    VkDescriptorSetLayoutBinding b[8]{};
    for (uint32_t i = 0; i < n; i++) b[i] = {i, types[i], 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
    li.bindingCount = n, li.pBindings = b;
    if (vkCreateDescriptorSetLayout(dev.device, &li, nullptr, &set) != VK_SUCCESS) return set = VK_NULL_HANDLE, undo();
    const VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, push};
    VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pi.setLayoutCount = 1, pi.pSetLayouts = &set, pi.pushConstantRangeCount = 1, pi.pPushConstantRanges = &pr;
    if (vkCreatePipelineLayout(dev.device, &pi, nullptr, &layout) != VK_SUCCESS) return layout = VK_NULL_HANDLE, undo();
    VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    mi.codeSize = size, mi.pCode = code;
    VkShaderModule m{};
    if (vkCreateShaderModule(dev.device, &mi, nullptr, &m) != VK_SUCCESS) return undo();
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, m, "main", nullptr};
    ci.layout = layout;
    const bool ok = vkCreateComputePipelines(dev.device, VK_NULL_HANDLE, 1, &ci, nullptr, &pipe) == VK_SUCCESS;
    vkDestroyShaderModule(dev.device, m, nullptr);
    return ok || undo();
}

/// The model's picture brought onto the upscaler's (dlss_nr_composite.comp), into nr_composed: the detail and colour
/// strengths and the highlight guard (as Bloodborne's port composes it), a smaller model's edit carried back up, or Native
/// HDR's residual; or RX_VK_DLSS_NR_DEBUG's view
bool nr_composite(VkCommandBuffer cmd, uint32_t width, uint32_t height, bool neural) {
    State& s = st();
    const VkDescriptorType types[] = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER};
    // (the shader's push constants, P, in its order)
    struct Push { int32_t w, h, iw, ih, ow, oh; float detail, color, guard; int32_t debug, hdr; };
    if (!s.nr_comp && !make_pipeline(DLSS_NR_COMPOSITE_COMP_SPV, sizeof DLSS_NR_COMPOSITE_COMP_SPV, types, 6, sizeof(Push),
                                    s.nr_set, s.nr_layout, s.nr_comp)) return false;
    if (!s.point) {
        VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        info.magFilter = info.minFilter = VK_FILTER_NEAREST;
        info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (vkCreateSampler(dev.device, &info, nullptr, &s.point) != VK_SUCCESS) return false;
    }
    const bool use_original=s.nr_hdr_active || s.nr_scaled;
    // (the upscaler's picture, or the HDR or smaller proxy the model saw: nr_composed is the picture's size)
    if (!make_image(cmd, s.nr_composed, VK_FORMAT_R16G16B16A16_SFLOAT, use_original ? s.nr_hdr_original.width : s.color.width, use_original ? s.nr_hdr_original.height : s.color.height)) return false;
    const TemporalImage& target = s.nr_composed;
    const uint32_t dw = use_original ? s.nr_original_w : width, dh = use_original ? s.nr_original_h : height;
    // The original's active subrect can be smaller than its allocation (dynamic-resolution DLSS inputs).
    Push pc{(int32_t)dw, (int32_t)dh, (int32_t)width, (int32_t)height,
        (int32_t)(use_original ? s.nr_original_w : width), (int32_t)(use_original ? s.nr_original_h : height),
        std::clamp(s.nr_controls.detail, 0, 200) / 100.0f, std::clamp(s.nr_controls.color, 0, 200) / 100.0f,
        std::clamp(s.nr_controls.highlight, 10, 80) / 10.0f, s.nr_controls.debug, s.nr_hdr_active ? 1 : s.nr_scaled ? 2 : 0};
    if (!neural && (pc.debug == 2 || pc.debug == 3)) pc.debug = 1;
    const VkDescriptorImageInfo info[] = {{s.point, s.color.view, VK_IMAGE_LAYOUT_GENERAL},
        {s.point, neural ? s.nr_output.view : s.color.view, VK_IMAGE_LAYOUT_GENERAL},
        {s.point, s.depth.view, VK_IMAGE_LAYOUT_GENERAL}, {s.point, s.motion.view, VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, target.view, VK_IMAGE_LAYOUT_GENERAL},
        {s.point, use_original ? s.nr_hdr_original.view : s.color.view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet writes[6]{};
    for (unsigned i = 0; i < 6; ++i) {
        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstBinding = i, writes[i].descriptorCount = 1, writes[i].descriptorType = types[i];
        writes[i].pImageInfo = &info[i];
    }
    full_barrier(cmd);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.nr_comp);
    vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.nr_layout, 0, 6, writes);
    vkCmdPushConstants(cmd, s.nr_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    vkCmdDispatch(cmd, (dw + 7) / 8, (dh + 7) / 8, 1);
    full_barrier(cmd);
    return true;
}

/// DLSS's preset for the DLSS model row's value model, in Quality's mode or another: RX_VK_DLSS_PRESET over it
/// (upscaler_rows.h dlss_preset)
unsigned wanted_preset(unsigned model, bool quality) {
    static const char* const env = getenv("RX_VK_DLSS_PRESET");
    // ((Triforce, 11-22, the performance audit's PRESENT-36, after Source A's and Source B's) with RX_VK_DLSS_CNN_VRAM=1 the
    // K row on a card under 7 GB asks for preset E, NVIDIA's CNN model (upscaler_rows.h cnn_for_vram); (12-08) under 9 GB in
    // Quality's mode. Said once each)
    const uint64_t vram = dlss_cnn_vram();
    const unsigned preset = upscaler_rows::dlss_preset((int)model, env && *env ? env : nullptr, vram, quality);
    static bool told[2];
    if (!told[quality] && vram && preset != upscaler_rows::dlss_preset((int)model, env && *env ? env : nullptr)) {
        told[quality] = true;
        logf("vk: NVIDIA DLSS: %llu MB of video memory: the K row draws with preset E%s (RX_VK_DLSS_CNN_VRAM=1)",
             (unsigned long long)(vram >> 20), quality ? " in Quality's mode" : "");
    }
    return preset;
}

/// DLSS's feature for this output size and preset, made when either changes (cmd: its creation's work): the engine's
/// prepare (vk_temporal.h)
int prepare(VkCommandBuffer cmd, uint32_t rw, uint32_t rh, uint32_t ow, uint32_t oh, bool hdr, uint32_t* in_w,
            uint32_t* in_h, const char** fail) {
    State& s = st();
    // ((Triforce, 11-21, the performance audit's PRESENT-37, after Source A's) the DLSS model row's preset once the row has
    // held it for RX_VK_DLSS_MODEL_SETTLE frames (30; 0: at once, as before): no feature for a preset stepped past)
    static const uint64_t settle_frames = dlss_checks::settle_frames(getenv("RX_VK_DLSS_MODEL_SETTLE"));
    const unsigned model = s.settle.pick((unsigned)opts.dlss_model, s.feature_model, s.feature != nullptr, texture_frame_no(),
                                         settle_frames);
    // ((Triforce, 12-08) the preset the row's value asks for in the mode of the feature there is (upscaler_rows.h cnn_for_vram:
    // the K row's E under 9 GB in Quality alone); the one made below asks for its own mode's)
    const unsigned kept_preset = wanted_preset(model, s.feature_quality);
    // (the quality mode the Render resolution row's fixed step asks for (dlss_checks.h mode_wanted; none at Auto and for DLAA):
    // another one makes the feature again though its range still holds the size, once the row has held it as the preset. A
    // feature at 50% or 58% was made in Quality's mode before, the first range that holds those sizes)
    const unsigned wanted = temporal_mode() == upscaler_rows::DLAA ? (unsigned)dlss_checks::ModeAny
                                                                   : (unsigned)dlss_checks::mode_wanted(resolution_scale());
    const unsigned mode_now = s.mode_settle.pick(wanted, s.feature_wanted, s.feature != nullptr, texture_frame_no(), settle_frames);
    const bool other_mode = wanted != dlss_checks::ModeAny && mode_now != s.feature_wanted;
    // ((Triforce, UPS-01) the feature there is takes this frame: its one render size, or any of its range (dlss_feature.h takes)
    const bool same_feature = s.feature && s.feature_ow == ow && s.feature_oh == oh && s.feature_preset == kept_preset &&
                              s.feature_hdr == hdr && !other_mode;
    if (same_feature && dlss_feature::takes(s.feature_exact, s.feature_rw, s.feature_rh, s.min_rw, s.min_rh, rw, rh))
        return *in_w = s.feature_rw, *in_h = s.feature_rh, 1;
    // (a feature of one render size, and a frame of another under the same output: the game changes the render size, so
    // from here on the features of this run are made for their mode's whole range)
    const bool found_range = dlss_feature::found_range(same_feature, s.feature_exact, s.feature_rw, s.feature_rh, rw, rh);
    static const char* const kNoMemory = "no video memory for its feature: tried again in a while";
    if (s.retry_frame && texture_frame_no() < s.retry_frame) return *fail = kNoMemory, 0;
    // (why it is made: in the log with its time, so a stall in play can be matched with one)
    char why[160];
    if (!s.feature && !s.features_made) snprintf(why, sizeof why, "the first");
    else if (!s.feature) snprintf(why, sizeof why, "again after it was let go");
    else if (s.feature_ow != ow || s.feature_oh != oh)
        snprintf(why, sizeof why, "the output went from %ux%u to %ux%u", s.feature_ow, s.feature_oh, ow, oh);
    else if (s.feature_preset != kept_preset)
        snprintf(why, sizeof why, "preset %c, was %c (the DLSS model row)", upscaler_rows::preset_letter(kept_preset),
                 upscaler_rows::preset_letter(s.feature_preset));
    else if (s.feature_hdr != hdr) snprintf(why, sizeof why, "the colour is %s now", hdr ? "HDR" : "LDR");
    else if (other_mode) snprintf(why, sizeof why, "the Render resolution row asks for another quality mode");
    else if (found_range)
        snprintf(why, sizeof why, "the render size went from %ux%u to %ux%u: for its mode's whole range from now on", s.feature_rw,
                 s.feature_rh, rw, rh);
    else
        snprintf(why, sizeof why, "the render size %ux%u left its range, %ux%u to %ux%u", rw, rh, s.min_rw, s.min_rh,
                 s.feature_rw, s.feature_rh);
    if (found_range) s.range_seen = true;
    // (the quality mode whose range of render sizes holds this one: the network's 3/4 is DLSS's MaxQuality range)
    // (DLAA's when the render size is the output's)
    static const NVSDK_NGX_PerfQuality_Value scaled[] = {NVSDK_NGX_PerfQuality_Value_MaxQuality, NVSDK_NGX_PerfQuality_Value_DLAA,
                                                        NVSDK_NGX_PerfQuality_Value_Balanced, NVSDK_NGX_PerfQuality_Value_MaxPerf,
                                                        NVSDK_NGX_PerfQuality_Value_UltraPerformance};
    static const NVSDK_NGX_PerfQuality_Value same[] = {NVSDK_NGX_PerfQuality_Value_DLAA, NVSDK_NGX_PerfQuality_Value_MaxQuality};
    // ((Triforce, 11-22, the performance audit's PRESENT-32, after Source A's) with RX_VK_DLSS_PREWARM=1 the one-size modes
    // only for NVIDIA DLAA: DLSS at the output's size (the Render resolution row's Auto, before the game lowers it) takes
    // the scaled mode whose range holds it, and the smaller sizes after it draw with the same feature instead of making a
    // second one in play (dlss_checks.h dlaa_feature). Off by default: as before, one size whenever the two are equal
    static const bool dlaa_rule = dlss_checks::prewarm_rule(getenv("RX_VK_DLSS_PREWARM"));
    const bool aa = dlss_checks::dlaa_feature(dlaa_rule, temporal_mode() == upscaler_rows::DLAA, rw, rh, ow, oh);
    const NVSDK_NGX_PerfQuality_Value* modes = aa ? same : scaled;   // (scaled: the row's own mode first, below)
    const size_t nmodes = aa ? 2 : 5;
    NVSDK_NGX_PerfQuality_Value mode = modes[0];
    unsigned max_w = 0, max_h = 0, min_w = 0, min_h = 0;
    bool found = aa;
    if (aa) max_w = min_w = ow, max_h = min_h = oh;   // (DLAA: the render size is the output's, one size)
    // (the row's own mode first among the scaled ones: mode_for takes the first range that holds the size)
    NVSDK_NGX_PerfQuality_Value order[5];
    if (!aa) {
        static const NVSDK_NGX_PerfQuality_Value asked[] = {
            NVSDK_NGX_PerfQuality_Value_MaxQuality, NVSDK_NGX_PerfQuality_Value_MaxQuality, NVSDK_NGX_PerfQuality_Value_Balanced,
            NVSDK_NGX_PerfQuality_Value_MaxPerf, NVSDK_NGX_PerfQuality_Value_UltraPerformance};
        size_t n = 0;
        order[n++] = asked[wanted < 5 ? wanted : 0];
        for (size_t i = 0; i < nmodes; i++)
            if (scaled[i] != order[0]) order[n++] = scaled[i];
        modes = order;
    }
    // ((Triforce, 11-22, the performance audit's PRESENT-38, after Source A's) every mode's range first, then the one that
    // takes this size (dlss_checks.h mode_for): the first that holds it, else the first it is outside of by a rounding. The
    // Render resolution row's shares are rounded up and NGX's sizes down, so at 2560x1440 the row's 33% (854x480) was in
    // no range (Ultra Performance is 853x480), DLSS was refused every frame and the game's own upscale ran with DLSS
    // chosen. RX_VK_DLSS_MODE_SLACK=0, or the lab's "dlssstrict" phases: only a range that holds the size, as before
    if (!found) {
        dlss_checks::ModeRange ranges[5];
        for (size_t i = 0; i < nmodes; i++) {
            unsigned w = 0, h = 0, xw = 0, xh = 0, nw = 0, nh = 0;
            float sharp = 0;
            if (NVSDK_NGX_FAILED(NGX_DLSS_GET_OPTIMAL_SETTINGS(s.caps, ow, oh, modes[i], &w, &h, &xw, &xh, &nw, &nh, &sharp)) || !w) continue;
            ranges[i] = {nw, nh, xw, xh, true};
        }
        static const bool slack_env = !(getenv("RX_VK_DLSS_MODE_SLACK") && atoi(getenv("RX_VK_DLSS_MODE_SLACK")) == 0);
        bool widened = false;
        const int at = dlss_checks::mode_for(ranges, nmodes, rw, rh, ow, oh, slack_env && !lab_ab::on("dlssstrict"), &widened);
        if (at >= 0) {
            const dlss_checks::ModeRange& r = ranges[at];
            // (a size taken by the slack is in the range from here on: the feature's reuse test takes it next frame)
            mode = modes[at], found = true;
            min_w = std::min<unsigned>(r.min_w, rw), min_h = std::min<unsigned>(r.min_h, rh);
            max_w = std::max<unsigned>(r.max_w, rw), max_h = std::max<unsigned>(r.max_h, rh);
            static bool told;
            if (widened && !told) {
                told = true;
                logf("vk: NVIDIA DLSS: %ux%u is a rounding outside mode %d's sizes for %ux%u (%ux%u to %ux%u): taken as that "
                     "mode's (RX_VK_DLSS_MODE_SLACK=0: refused, the game's upscale runs)", rw, rh, (int)mode, ow, oh, r.min_w,
                     r.min_h, r.max_w, r.max_h);
            }
        }
    }
    // (a size no mode takes: the feature there is stays, so the next size one takes does not make it again)
    if (!found) {
        // (the size in the log. vk_temporal.cpp's fail() logs a reason again only when its pointer changes: two buffers, the
        // other one for a new size, so each refused size is logged once, by fail() as any reason)
        static char refused[2][112];
        static unsigned last[4];
        static int at = 0;
        if (last[0] != rw || last[1] != rh || last[2] != ow || last[3] != oh) {
            at ^= 1;
            snprintf(refused[at], sizeof refused[at], "no DLSS mode takes the render size %ux%u for %ux%u", rw, rh, ow, oh);
            last[0] = rw, last[1] = rh, last[2] = ow, last[3] = oh;
        }
        return *fail = refused[at], 0;
    }
    // ((Triforce, 12-08) the preset of the mode found: the K row's E under 9 GB in Quality alone, RX_VK_DLSS_CNN_VRAM=1)
    const bool quality = mode == NVSDK_NGX_PerfQuality_Value_MaxQuality;
    const unsigned preset = wanted_preset(model, quality);
    // (what a creation is refused for: the output, the quality mode, the preset and HDR. The quality mode with them: the
    // Render resolution row asks for another feature of the same output, and a refusal for one mode held the others off too.
    // Until one of them changes, or DLSS is let go: release)
    const uint64_t key = (uint64_t)ow << 44 ^ (uint64_t)oh << 24 ^ (uint64_t)((int)mode & 7) << 8 ^ (uint64_t)preset << 1 ^
                         (hdr ? 1 : 0) ^ 1ull << 63;
    if (s.refused == key) return *fail = "its feature was not made", 0;
    if (s.feature) {   // (only now is the old one let go: a mode takes this size, and a feature is made for it)
        NVSDK_NGX_Handle* old = s.feature;
        temporal_later([old] { NVSDK_NGX_VULKAN_ReleaseFeature(old); });
        s.feature = nullptr;
        s.feature_quality = false;
        feature_quality_now.store(false, std::memory_order_relaxed);
    }
    // (the DLSS model row's preset for every mode, K by default: NVIDIA's transformer model. 0: NVIDIA's own per mode.
    // ((Triforce, 12-08) Quality's hint its own: the K row's E under 9 GB there, RX_VK_DLSS_CNN_VRAM=1)
    static_assert(NVSDK_NGX_DLSS_Hint_Render_Preset_K == 11 && NVSDK_NGX_DLSS_Hint_Render_Preset_L == 12 &&
                  NVSDK_NGX_DLSS_Hint_Render_Preset_M == 13 && NVSDK_NGX_DLSS_Hint_Render_Preset_Default == 0 &&
                  NVSDK_NGX_DLSS_Hint_Render_Preset_E == upscaler_rows::kPresetE);   // ((Triforce, PRESENT-36) E)
    NVSDK_NGX_Parameter_SetUI(s.params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality, wanted_preset(model, true));
    const unsigned other_preset = wanted_preset(model, false);
    for (const char* k : {NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced,
                          NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance,
                          NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance,
                          NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraQuality})
        NVSDK_NGX_Parameter_SetUI(s.params, k, other_preset);
    NVSDK_NGX_DLSS_Create_Params cp{};
    // ((Triforce, 11-21, the upscaler audit's UPS-01) a fixed share's feature for its own render size, not the largest its
    // mode allows (NGX answers the output's own size for that: 2.25 times the pixels at Quality, 9 at Ultra Performance, for
    // a feature whose cost and memory follow the size it is made for; NVIDIA's guide has the render size passed to the
    // creation). For the mode's whole range where the game changes the render size: the Render resolution row's Auto, or a
    // size seen changing under one output in this run. RX_VK_DLSS_FEATURE_MAX=1: always the largest, as before
    static const bool whole_range = dlss_feature::whole_range(getenv("RX_VK_DLSS_FEATURE_MAX"));
    const dlss_feature::Size made =
        dlss_feature::size(aa, whole_range || s.range_seen || applied_resolution() == 0, rw, rh, max_w, max_h);   // ((Triforce, 11-26) as applied)
    cp.Feature.InWidth = made.w, cp.Feature.InHeight = made.h, cp.Feature.InTargetWidth = ow, cp.Feature.InTargetHeight = oh;
    cp.Feature.InPerfQualityValue = mode;
    // (LDR colour, already tonemapped: no exposure; motion at the render size, not jittered; depth not reversed)
    cp.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;
    // (linear HDR colour, when the chain says so: the scene before the game's exposure and tone mapping, or an RGBA16F
    // scene's picture (local, RenoDX port), so DLSS finds the exposure itself)
    if (hdr) cp.InFeatureCreateFlags |= NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
    const auto t0 = std::chrono::steady_clock::now();
    ::mkwvk::rec::boundary(::mkwvk::rec::B_DIRECT);   // (NGX records into cmd itself: what this thread recorded through vk_work.h reaches cmd first)
    const NVSDK_NGX_Result r = NGX_VULKAN_CREATE_DLSS_EXT(cmd, 1, 1, &s.feature, s.params, &cp);
    const double made_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    note_work(cmd);   // (NGX's own commands, which vk_work.h does not see: the next full_barrier is not left out)
    if (NVSDK_NGX_FAILED(r) || !s.feature) {
        logf("vk: NVIDIA DLSS: its feature was not made (%#x) for %ux%u -> %ux%u", (unsigned)r, made.w, made.h, ow, oh);
        s.feature = nullptr;
        // (out of video memory passes, when the game lets an area's textures go: not the end of DLSS for the run, as any
        // failure was before. Anything else is)
        constexpr int kMemoryRetries = 3;
        if (r == NVSDK_NGX_Result_FAIL_OutOfGPUMemory && s.retries < kMemoryRetries) {
            s.retries++;
            s.retry_frame = texture_frame_no() + 600;
            logf("vk: NVIDIA DLSS: out of video memory: the game's upscale until frame %llu, then try %d of %d",
                 (unsigned long long)s.retry_frame, s.retries, kMemoryRetries);
            return *fail = kNoMemory, 0;
        }
        // ((Triforce, upstream 6770b115 #2550) any other failure: the game's upscale until a DLSS setting (preset, output,
        // HDR) changes, not for the rest of the run. Quick DLSS model switches left several features alive, and NGX then
        // refused the next one (0xbad00002): DLSS was gone until a restart, with no word why)
        s.refused = key;
        logf("vk: NVIDIA DLSS: the game's upscale until a DLSS setting changes (the DLSS model row, the quality mode the "
             "Render resolution row asks for, the output, HDR) or the Upscaler row leaves DLSS and comes back");
        return *fail = "its feature was not made", 0;
    }
    s.retries = 0, s.retry_frame = 0, s.refused = 0;
    s.feature_rw = made.w, s.feature_rh = made.h, s.feature_ow = ow, s.feature_oh = oh, s.min_rw = min_w, s.min_rh = min_h;
    s.feature_exact = made.exact;
    s.feature_preset = preset, s.feature_hdr = hdr;
    s.feature_model = model, s.feature_quality = quality;
    feature_quality_now.store(quality, std::memory_order_relaxed);
    s.feature_wanted = wanted;
    s.features_made++;
    logf("vk: NVIDIA DLSS: feature %llu made (%s; frame %llu, %.1f ms of CPU): %ux%u (%ux%u to %ux%u) -> %ux%u, mode %d, "
         "preset %c%s; made for %ux%u%s", (unsigned long long)s.features_made, why, (unsigned long long)texture_frame_no(),
         made_ms, rw, rh, min_w, min_h, max_w, max_h, ow, oh, (int)mode, upscaler_rows::preset_letter(preset),
         preset ? "" : " (NVIDIA's default)", made.w, made.h,
         made.exact ? ", this render size alone (RX_VK_DLSS_FEATURE_MAX=1: its mode's largest)" : ", the largest of its range");
    *in_w = s.feature_rw, *in_h = s.feature_rh;
    return 2;   // (a new history)
}

bool start() { return ngx_init(); }

bool evaluate(VkCommandBuffer cmd, const TemporalFrame& f) {
    State& s = st();
    NVSDK_NGX_Resource_VK color = resource(f.color, false), depth = resource(f.depth, false), mv = resource(f.motion, false),
                          output = resource(f.output, true);
    NVSDK_NGX_VK_DLSS_Eval_Params ep{};
    ep.Feature.pInColor = &color, ep.Feature.pInOutput = &output;
    ep.pInDepth = &depth, ep.pInMotionVectors = &mv;
    ep.InJitterOffsetX = f.jitter[0], ep.InJitterOffsetY = f.jitter[1];   // (render pixels, x right and y down)
    ep.InRenderSubrectDimensions = {f.render_w, f.render_h};
    ep.InReset = f.reset ? 1 : 0;
    ep.InMVScaleX = ep.InMVScaleY = 1.0f;
    // ((Triforce) what the scene's transparent draws changed, when RX_VK_REACTIVE asks for it and there were any
    // (vk_reactive.h): DLSS's mask of where to lean on this frame's colour, as large as the chain's inputs. Without one the
    // parameter stays null, as before)
    NVSDK_NGX_Resource_VK bias{};
    if (reactive::Mask m; reactive::mask(cmd, f.render_w, f.render_h, f.color.width, f.color.height, f.color.view, m)) {
        bias = NVSDK_NGX_Create_ImageView_Resource_VK(m.view, m.image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}, m.format,
                                                      m.image_width, m.image_height, false);
        ep.pInBiasCurrentColorMask = &bias;
    }
    ::mkwvk::rec::boundary(::mkwvk::rec::B_DIRECT);   // (NGX records into cmd itself: what this thread recorded through vk_work.h reaches cmd first)
    const NVSDK_NGX_Result r = NGX_VULKAN_EVALUATE_DLSS_EXT(cmd, s.feature, s.params, &ep);
    note_work(cmd);   // (as at its creation: the barrier after it, and the game's next one, are recorded)
    if (NVSDK_NGX_FAILED(r)) {
        logf("vk: NVIDIA DLSS: its evaluation failed (%#x)", (unsigned)r);
        return false;
    }
    return true;
}

void release() {
    State& s = st();
    s.refused = 0;   // (another engine chosen, or the chain idle: DLSS asked again makes its feature again)
    if (!s.feature) return;
    NVSDK_NGX_Handle* old = s.feature;
    temporal_later([old] { NVSDK_NGX_VULKAN_ReleaseFeature(old); });
    s.feature = nullptr;
    s.feature_quality = false;
    feature_quality_now.store(false, std::memory_order_relaxed);
    s.feature_rw = s.feature_rh = s.feature_ow = s.feature_oh = s.min_rw = s.min_rh = 0;
    s.feature_exact = false;
}

uint64_t memory() {
    State& s = st();
    unsigned long long ngx = 0;
    return s.caps && NVSDK_NGX_SUCCEED(NGX_DLSS_GET_STATS(s.caps, &ngx)) ? (uint64_t)ngx : 0;
}

const TemporalEngine kEngine{"NVIDIA DLSS", "DLSS", start, prepare, evaluate, release, memory};

}  // namespace

// ---- ((Triforce) DLSS 5's entry points: vk_dlss.h ----
dlss_nr::Issue dlss_nr_check(bool refresh) {
    if (refresh) nr_refresh.store(true, std::memory_order_relaxed);
    return dlss_nr_issue();
}
bool dlss_nr_offered() {
#ifdef _WIN32
    if (!nr_files_ready()) return false;
    static const bool found = [] {   // (once a run: the menu asks at each drawing)
        const NrFiles& f = nr_files();
        if (!f.nvidia.empty())
            logf("vk: DLSS 5: NVIDIA's nvngx_dlssnr.dll found in %s: the Graphics tab's DLSS 5 rows show", shown(f.nvidia.parent_path()).c_str());
        else if (!f.fp16.empty())
            logf("vk: DLSS 5: the community FP16 nvngx_dlssnr.dll found: the Graphics tab's DLSS 5 rows show");
        return !f.nvidia.empty() || !f.fp16.empty();
    }();
#elif defined(__linux__)
    static const bool found = env_switch("RX_VK_DLSS_NR_LINUX") > 0;   // (native NGX looks for its own runtime)
#else
    constexpr bool found = false;
#endif
    return found && dev.props.vendorID == 0x10de;
}
bool dlss_nr_model_offered() {
#ifdef _WIN32
    if (!dlss_nr_offered()) return false;
    const NrFiles& f = nr_files();
    return dlss_nr::model_row(nr_rtx50(), {!f.nvidia.empty(), !f.fp16.empty()});
#else
    return false;   // (Linux: no FP16 file, no choice)
#endif
}
void dlss_nr_retry() { dlss_nr_check(true); }
bool dlss_nr_pending() { return nr_refresh.load(std::memory_order_relaxed); }

void dlss_nr_idle() {
    const bool closing = nr_closing.load(std::memory_order_acquire);
    if (!dlss_nr_pending() && !nr_resources.load(std::memory_order_relaxed) && !closing) return;
    std::lock_guard lock(st().mu);
    if (closing) {   // (the exit, dlss_nr_close: let go now, also on a frame with no upscale, a menu or the title)
        nr_close_presents.fetch_add(1, std::memory_order_relaxed);
        if (nr_resources.load(std::memory_order_relaxed)) drop_nr();
        return;
    }
    // (a check asked for, also while DLSS 5 is Off: NGX is asked on this recording thread only)
    if (dlss_nr_pending()) nr_preflight();
    // ((Triforce) no upscaler DLSS 5 runs over, the chain's or AMD FSR 3.1, for 120 frames: what it made let go)
    if (!upscaler_rows::supports_nr(nr_upscaler_now()) && texture_frame_no()-st().nr_last_eval>120) drop_nr();
}
// (no feature of DLSS's own is needed: the chain gives the upscaler's picture, depth and motion, whichever engine upscaled)
bool dlss_nr_chain(VkCommandBuffer cmd, TemporalFrame& f, bool native_hdr, TemporalImage& result) {
    // (Off with nothing of DLSS 5's made: no lock taken, so a frame never waits behind NGX's start on another thread)
    if (!nr_metrics.requested.load(std::memory_order_relaxed) && !nr_resources.load(std::memory_order_relaxed)) return false;
    State& s=st();
    std::lock_guard lock(s.mu);
    if (nr_closing.load(std::memory_order_acquire)) {   // (the exit, dlss_nr_close: nothing made again, what was made let go)
        if (nr_resources.load(std::memory_order_relaxed)) drop_nr();
        return false;
    }
    { std::lock_guard controls(nr_controls_mutex); s.nr_controls=nr_controls; }
    const bool hdr_route = native_hdr;
    if (!s.nr_controls.requested) {   // (Off, whatever RX_VK_DLSS_NR_DEBUG asks: its views are of DLSS 5 On)
        if (nr_resources.load(std::memory_order_relaxed)) { bool reset=f.reset; neural_render(cmd,1,1,reset); }
        return false;   // (Off: nothing prepared, made or dispatched; what was made is let go after two seconds)
    }
    if (s.nr_hdr_active != hdr_route) { drop_nr(); s.nr_hdr_active=hdr_route; }
    const auto failed = [&](dlss_nr::Issue issue, const char* operation) {
        logf("vk: DLSS 5 Neural Rendering: %s failed; original upscaler output retained", operation);
        s.nr_failed=true;
        nr_issue_set(issue);
        drop_nr();
        return false;
    };
    if (!nr_preflight()) {
        if (s.nr_feature) drop_nr();
        return false;
    }
    nr_resources.store(true,std::memory_order_relaxed);
    s.color=f.output;
    const uint32_t full_w=f.output.width, full_h=f.output.height;
    const int64_t now_ms=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const int scale=s.nr_scale.take(f.nr_scale,now_ms);   // (the row's arrows: one make at the size they stop at)
    const uint32_t w=dlss_nr::extent(full_w,scale), h=dlss_nr::extent(full_h,scale);
    s.nr_scaled=w!=full_w || h!=full_h;
    s.nr_original_w=full_w;s.nr_original_h=full_h;
    s.nr_hdr_original=s.color;
    if (!w || !h || !f.render_w || !f.render_h || !s.color.view || !f.depth.view || !f.motion.view ||
        w>s.color.width || h>s.color.height || f.render_w>f.depth.width || f.render_h>f.depth.height ||
        f.render_w>f.motion.width || f.render_h>f.motion.height)
        return failed(dlss_nr::Issue::render_failed,"invalid chain inputs");
    // Real depth/motion are resampled at the pass extent. Motion remains in pixels of that extent.
    const VkDescriptorType types[]={VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
    if (!s.nr_inputs && !make_pipeline(DLSS_NR_INPUTS_COMP_SPV,sizeof DLSS_NR_INPUTS_COMP_SPV,types,4,20,s.nr_inputs_set,s.nr_inputs_layout,s.nr_inputs)) return failed(dlss_nr::Issue::render_failed,"input pipeline creation");
    if (!s.point) {
        VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO}; info.magFilter=info.minFilter=VK_FILTER_NEAREST;
        info.addressModeU=info.addressModeV=info.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (vkCreateSampler(dev.device,&info,nullptr,&s.point)!=VK_SUCCESS) return failed(dlss_nr::Issue::out_of_memory,"input sampler creation");
    }
    if (!make_image(cmd,s.nr_depth,VK_FORMAT_R32_SFLOAT,w,h) ||
        !make_image(cmd,s.nr_motion,VK_FORMAT_R16G16_SFLOAT,w,h)) return failed(dlss_nr::Issue::out_of_memory,"input image creation");
    const VkDescriptorImageInfo info[]={{s.point,f.depth.view,VK_IMAGE_LAYOUT_GENERAL},{s.point,f.motion.view,VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE,s.nr_depth.view,VK_IMAGE_LAYOUT_GENERAL},{VK_NULL_HANDLE,s.nr_motion.view,VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet writes[4]{};
    for (unsigned i=0;i<4;++i) { writes[i]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; writes[i].dstBinding=i; writes[i].descriptorCount=1; writes[i].descriptorType=types[i]; writes[i].pImageInfo=&info[i]; }
    struct Push { int w,h,sw,sh,flip; } push{int(w),int(h),int(f.render_w),int(f.render_h),f.depth_reversed ? 1 : 0};
    full_barrier(cmd); vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,s.nr_inputs);
    vkCmdPushDescriptorSetKHR(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,s.nr_inputs_layout,0,4,writes);
    vkCmdPushConstants(cmd,s.nr_inputs_layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof push,&push);
    vkCmdDispatch(cmd,(w+7)/8,(h+7)/8,1); full_barrier(cmd);
    s.depth=s.nr_depth; s.motion=s.nr_motion;
    if (hdr_route || s.nr_scaled) {
        s.nr_hdr_original = s.color;
        const VkDescriptorType pt[]={VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
        if (!s.nr_proxy_pipe && !make_pipeline(DLSS_NR_HDR_PROXY_COMP_SPV,sizeof DLSS_NR_HDR_PROXY_COMP_SPV,pt,2,20,s.nr_proxy_set,s.nr_proxy_layout,s.nr_proxy_pipe)) return failed(dlss_nr::Issue::render_failed,"HDR proxy pipeline");
        if (!make_image(cmd,s.nr_hdr_proxy,VK_FORMAT_R16G16B16A16_SFLOAT,w,h)) return failed(dlss_nr::Issue::out_of_memory,"HDR proxy image");
        const VkDescriptorImageInfo pi[]={{s.point,s.nr_hdr_original.view,VK_IMAGE_LAYOUT_GENERAL},{VK_NULL_HANDLE,s.nr_hdr_proxy.view,VK_IMAGE_LAYOUT_GENERAL}};
        VkWriteDescriptorSet pw[2]{};
        for(unsigned i=0;i<2;++i) {pw[i]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};pw[i].dstBinding=i;pw[i].descriptorCount=1;pw[i].descriptorType=pt[i];pw[i].pImageInfo=&pi[i];}
        const int extent[]={int(w),int(h),int(full_w),int(full_h),hdr_route ? 1 : 0};
        full_barrier(cmd);vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,s.nr_proxy_pipe);
        vkCmdPushDescriptorSetKHR(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,s.nr_proxy_layout,0,2,pw);
        vkCmdPushConstants(cmd,s.nr_proxy_layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof extent,extent);
        vkCmdDispatch(cmd,(w+7)/8,(h+7)/8,1);full_barrier(cmd);
        s.color=s.nr_hdr_proxy;
    }
    bool reset=f.reset;
    if (s.nr_controls.debug!=s.nr_last_debug) reset=true, s.nr_last_debug=s.nr_controls.debug;
    const bool debug=s.nr_controls.debug!=0;
    const bool buffer_view=s.nr_controls.debug==1 || s.nr_controls.debug>=4;
    const bool neural=!buffer_view && neural_render(cmd,w,h,reset);
    if (s.nr_failed) return false;
    if (buffer_view) s.nr_running=false;
    // (the model's picture always comes through the composite: the detail and colour strengths and the highlight guard)
    if (!debug && !neural) return false;
    if (!nr_composite(cmd,w,h,neural)) return failed(dlss_nr::Issue::render_failed,"compositing");
    result=s.nr_composed;
    return true;
}

bool dlss_nr_closing() { return nr_closing.load(std::memory_order_acquire); }

void dlss_nr_close() {
    // (NVIDIA's model, or the community file through the direct path, keeps its own GPU memory. Left made at the exit, the
    // process ended while frames that used it were still on the GPU, and its library let that memory go as it was unloaded:
    // the driver's "MMU Fault" and a GPU reset at about one exit in ten with DLSS 5 On (none with it Off), once a reset that
    // never came back. Here it is made no more, and the recording thread lets it go as it lets it go in play (drop_nr): its
    // release (temporal_later) runs once the frames that used it are done on the GPU. Waited for here while frames come, 2 s
    // at most: a renderer that stopped presenting (0.5 s with none: a hung renderer, Windows ending the session in its 4 s)
    // leaves it to the process's end, as before. DLSS 5's lock is tried, never waited for: a recording thread stalled in
    // NGX with it held, in the model's making or its run, leaves the exit to the same limits)
    nr_closing.store(true, std::memory_order_release);
    State& s = st();
    enum class Seen { busy, settled, made };
    const auto look = [&s] {
        std::unique_lock lock(s.mu, std::try_to_lock);
        if (!lock.owns_lock()) return Seen::busy;
        return !nr_resources.load(std::memory_order_relaxed) && (!s.nr_retiring || s.nr_retiring->load(std::memory_order_acquire))
                   ? Seen::settled : Seen::made;
    };
    Seen seen = look();
    if (seen == Seen::settled) return;   // (never made this run, or let go already)
    const auto started = std::chrono::steady_clock::now();
    auto last_present = started;
    uint64_t presents = nr_close_presents.load(std::memory_order_relaxed);
    bool made = seen == Seen::made, done = false, stalled = false;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        seen = look();
        made |= seen == Seen::made;
        if ((done = seen == Seen::settled)) break;
        const auto now = std::chrono::steady_clock::now();
        const uint64_t p = nr_close_presents.load(std::memory_order_relaxed);
        if (p != presents) { presents = p; last_present = now; }
        if (now - last_present >= std::chrono::milliseconds(500)) { stalled = true; break; }
        if (now - started >= std::chrono::seconds(2)) break;
    }
    if (done && !made) return;   // (the lock only busy at first: nothing of DLSS 5's was there to let go)
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    if (done) logf("vk: DLSS 5 Neural Rendering: let go for the exit (%lld ms, its frames done on the GPU)", (long long)ms);
    else logf("vk: DLSS 5 Neural Rendering: not let go for the exit (%s): left to the process's end",
              stalled ? "no frame presented for 0.5 s" : "its frames not done on the GPU within 2 s");
}

bool dlss_built() { return true; }
const TemporalEngine* dlss_engine() { return &kEngine; }
bool dlss_feature_quality() { return feature_quality_now.load(std::memory_order_relaxed); }

void dlss_instance_extensions(std::vector<const char*>& want, const std::vector<VkExtensionProperties>& all) {
    if (env_switch("RX_VK_DLSS") == 0) return;
    for (const auto& e : all)
        if (!strcmp(e.extensionName, VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME)) {
            want.push_back(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME);
            return;
        }
}

void dlss_device_extensions(std::vector<const char*>& want, const std::vector<VkExtensionProperties>& all) {
    // (NGX's: VK_NVX_binary_import and VK_NVX_image_view_handle, with push descriptors and buffer device addresses,
    // which the replay enables already: core 1.2's bufferDeviceAddress stands for VK_EXT_buffer_device_address. The NVX ones
    // are on whenever the device has them, so the Insert menu's row needs no restart)
    if (env_switch("RX_VK_DLSS") == 0) return;
    bool both = true;
    for (const char* name : {VK_NVX_BINARY_IMPORT_EXTENSION_NAME, VK_NVX_IMAGE_VIEW_HANDLE_EXTENSION_NAME}) {
        bool have = false, listed = false;
        for (const auto& e : all) have |= !strcmp(e.extensionName, name);
        for (const char* w : want) listed |= !strcmp(w, name);
        if (have && !listed) want.push_back(name);
        both &= have;
    }
    // (NVIDIA's own extensions: without them this is not an NVIDIA GPU, or not one NGX runs on. With them, NGX says, in
    // dlss_probe or at the first upscale: a GTX has them too)
    if (!both) g_why = DLSS_NEEDS_RTX;
}

void dlss_probe() {
    if (dlss_why() != DLSS_OK || g_why.load(std::memory_order_relaxed) >= 0 || !dev.device) return;
    ngx_init();
}

// ---- ((Triforce) 12-02) DLSS frame generation through NGX itself (vk_dlss.h dlss_fg_frame): Linux, where Streamline is not ----
// NGX's DLSS-G runtime (libnvidia-ngx-dlssg.so.*, beside DLSS's in the game's ngx folder) is called directly. Written from
// NVIDIA's headers (nvsdk_ngx_helpers_dlssg_vk.h) and this renderer's own frame inputs (vk_fsr3_inputs.h); the shape is
// based on work by Capra_Calvis (GPL-3 NGX branch), reworked here

namespace {

struct FgState {
    std::mutex mu;
    bool tried = false, ok = false;
    // (fg_start's answer for the readers that do not take mu each frame: 0 not asked yet, 1 runs, 2 does not; set last, once
    // max_frames and version are final, and never changed after)
    std::atomic<int> state{0};
    std::atomic<bool> failed{false};   // (create or evaluate failed: off for the session, docs/framegen-resource-failure.md)
    int max_frames = 0;
    NVSDK_NGX_Parameter* params = nullptr;   // (its own: DLSS's are set for Super Resolution)
    NVSDK_NGX_Handle* feature = nullptr;
    uint32_t w = 0, h = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    char version[24] = "";   // (the runtime's, from its file name)
    // (a feature made again, for another size: released a few presents on, once the frame sets that used it are shown)
    std::deque<std::pair<NVSDK_NGX_Handle*, int>> old;
    // ((Triforce) the process is about to exit, dlss_fg_close: made no more; what was made let go by the recording thread
    // (dlss_fg_let_go), retiring set true once it is freed)
    std::atomic<bool> closed{false};
    std::shared_ptr<std::atomic<bool>> retiring;
};
FgState& fgs() {
    static FgState s;
    return s;
}

/// The newest DLSS-G runtime in NGX's folders, as NGX picks it (dlss_checks.h parse_dlssg_runtime); version "" when none
void fg_runtime_version(const std::vector<fs::path>& dirs, char* out, size_t n) {
    dlss_checks::RuntimeVersion best;
    for (const fs::path& d : dirs) {
        std::error_code ec;
        for (fs::directory_iterator it(d, ec), end; !ec && it != end; it.increment(ec)) {
            const dlss_checks::RuntimeVersion v = dlss_checks::parse_dlssg_runtime(it->path().filename().string());
            if (dlss_checks::newer_runtime(v, best)) best = v;
        }
    }
    if (best.ok) snprintf(out, n, "%s", dlss_checks::runtime_text(best));
}

/// Whether NGX may be asked about DLSS-G at all: the device exists (before it, ngx_init would stick as tried and DLSS-G would be
/// lost for the session), it is NVIDIA's, and RX_VK_DLSS=0 has not turned DLSS off. The one guard in front of every path
/// that reaches ngx_init (fg_start); while it fails nothing is marked as tried
bool fg_allowed() {
    return dev.device && dev.props.vendorID == 0x10DE && dlss_why() != DLSS_ENV_OFF;
}

bool fg_probe(FgState& g) {
    if (!ngx_init()) return false;   // (ngx_init says why)
    State& s = st();
    int available = 0;
    unsigned max = 0;
    NVSDK_NGX_Parameter_GetI(s.caps, NVSDK_NGX_Parameter_FrameGeneration_Available, &available);
    NVSDK_NGX_Parameter_GetUI(s.caps, NVSDK_NGX_DLSSG_Parameter_MultiFrameCountMax, &max);
    if (!available) {
        int needs = 0, init = 0;
        NVSDK_NGX_Parameter_GetI(s.caps, NVSDK_NGX_Parameter_FrameGeneration_NeedsUpdatedDriver, &needs);
        NVSDK_NGX_Parameter_GetI(s.caps, NVSDK_NGX_Parameter_FrameGeneration_FeatureInitResult, &init);
        logf("vk: NGX DLSS frame generation is not available (needs a newer driver: %d, NGX's answer %#x; its runtime "
             "libnvidia-ngx-dlssg.so.* belongs in the game's ngx folder)", needs, (unsigned)init);
        return false;
    }
    if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_AllocateParameters(&g.params)) || !g.params) {
        logf("vk: NGX DLSS frame generation: no parameters from NGX");
        return false;
    }
    g.max_frames = max ? (int)max : 1;
    g.ok = true;
    fg_runtime_version(s.dirs, g.version, sizeof g.version);
    logf("vk: NGX DLSS frame generation %s is available: up to %d made frame(s) between two of the game's",
         g.version[0] ? g.version : "(version unknown)", g.max_frames);
    return true;
}

/// NGX asked once (g.mu held): whether DLSS-G runs here, how many frames it can make, the runtime's version (logged once).
/// Not at all (false, nothing marked as tried) while fg_allowed says no
bool fg_start(FgState& g) {
    if (!fg_allowed()) return false;
    if (g.tried) return g.ok;
    g.tried = true;
    const bool ok = fg_probe(g);
    g.state.store(ok ? 1 : 2, std::memory_order_release);
    return ok;
}

/// Ours (row major, column vectors) as NGX takes it (row vectors): transposed
void fg_matrix(float m[4][4], const float* v) {
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) m[r][c] = v[4 * c + r];
}

bool fg_inverse(const float* m, float out[16]) {
    static const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    return dlss_math::reprojection(m, identity, out);
}

/// Off for the session, one log line (g.mu held): the caller's frames come from the fallback (vk_framegen.cpp framegen_row_value)
void fg_fail(FgState& g, const char* what, unsigned result) {
    if (g.failed.exchange(true)) return;
    logf("vk: NGX DLSS frame generation: %s (%#x); off for this run, %s takes over where it can", what, result,
         "FSR 3.1 or the renderer's own interpolation");
}

}  // namespace

bool dlss_fg_available() {
    if (!fg_allowed()) return false;
    FgState& g = fgs();
    // (read every frame by the effective row: once answered, no lock, the record thread may hold mu during feature creation)
    if (const int st = g.state.load(std::memory_order_acquire)) return st == 1;
    std::lock_guard lk(g.mu);
    return fg_start(g);
}

bool dlss_fg_failed() { return fgs().failed.load(std::memory_order_relaxed); }

const char* dlss_fg_version() {
    FgState& g = fgs();
    return g.state.load(std::memory_order_acquire) == 1 ? g.version : "";   // (final once state says 1)
}

int dlss_fg_max_frames() {
    if (!fg_allowed()) return 0;
    FgState& g = fgs();
    if (const int st = g.state.load(std::memory_order_acquire)) return st == 1 ? g.max_frames : 0;
    std::lock_guard lk(g.mu);
    return fg_start(g) ? g.max_frames : 0;
}

bool dlss_fg_frame(VkCommandBuffer cmd, const DlssFgFrame& f, int count, int index, VkImage out, VkImageView out_view) {
    if (!cmd || !f.color || !f.color_view || !f.depth || !f.motion || !out || !out_view || count < 1 || index < 1 ||
        index > count || !f.width || !f.height || !f.render_w || !f.render_h)
        return false;
    FgState& g = fgs();
    std::lock_guard lk(g.mu);
    // ((Triforce) the exit, dlss_fg_close: nothing made or run again)
    if (g.closed.load(std::memory_order_acquire)) return false;
    if (g.failed.load(std::memory_order_relaxed) || !fg_start(g) || count > g.max_frames) return false;
    // (the features let go of earlier, once enough presents have passed)
    if (index == 1)
        for (auto it = g.old.begin(); it != g.old.end();) {
            if (--it->second <= 0) {
                NVSDK_NGX_VULKAN_ReleaseFeature(it->first);
                it = g.old.erase(it);
            } else {
                ++it;
            }
        }
    bool reset = f.reset;
    if (g.feature && (g.w != f.width || g.h != f.height || g.format != f.color_format)) {
        g.old.emplace_back(g.feature, 8);
        g.feature = nullptr;
    }
    if (!g.feature) {
        NVSDK_NGX_DLSSG_Create_Params cp{};
        cp.Width = f.width, cp.Height = f.height, cp.NativeBackbufferFormat = (unsigned)f.color_format;
        cp.RenderWidth = f.render_w, cp.RenderHeight = f.render_h, cp.DynamicResolutionScaling = true;
        NVSDK_NGX_Parameter_SetUI(g.params, NVSDK_NGX_DLSSG_Parameter_Width, f.width);
        NVSDK_NGX_Parameter_SetUI(g.params, NVSDK_NGX_DLSSG_Parameter_Height, f.height);
        // (NGX records its own commands into cmd: the recorder's direct boundary before, the work noted after, as for
        // Super Resolution above and the threaded replay's rules, vk_work.h and tests/test_recorder_sync.py)
        ::mkwvk::rec::boundary(::mkwvk::rec::B_DIRECT);
        const NVSDK_NGX_Result r = NGX_VK_CREATE_DLSSG(cmd, 1, 1, &g.feature, g.params, &cp);
        note_work(cmd);
        if (NVSDK_NGX_FAILED(r) || !g.feature) {
            g.feature = nullptr;
            fg_fail(g, "its feature was not made", (unsigned)r);
            return false;
        }
        g.w = f.width, g.h = f.height, g.format = f.color_format;
        reset = true;
        logf("vk: NGX DLSS frame generation: feature made for %ux%u (format %d, render %ux%u)", f.width, f.height,
             (int)f.color_format, f.render_w, f.render_h);
    }

    float projection[16], clip_to_prev[16], clip_to_view[16], prev_to_clip[16];
    dlss_math::depth_clip_projection(f.projection, f.flip_depth, projection);
    dlss_math::depth_clip_reprojection(f.clip_to_prev, f.flip_depth, clip_to_prev);
    if (!fg_inverse(projection, clip_to_view) || !fg_inverse(clip_to_prev, prev_to_clip)) {
        static int told;
        if (!told++) logf("vk: NGX DLSS frame generation: a projection without an inverse; no frame made");
        return false;
    }

    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    NVSDK_NGX_Resource_VK back = NVSDK_NGX_Create_ImageView_Resource_VK(f.color_view, f.color, range, f.color_format, f.width,
                                                                        f.height, false);
    NVSDK_NGX_Resource_VK depth = NVSDK_NGX_Create_ImageView_Resource_VK(f.depth, f.depth_image, range, VK_FORMAT_R32_SFLOAT,
                                                                         f.render_w, f.render_h, false);
    NVSDK_NGX_Resource_VK motion = NVSDK_NGX_Create_ImageView_Resource_VK(f.motion, f.motion_image, range,
                                                                          VK_FORMAT_R16G16_SFLOAT, f.render_w, f.render_h, false);
    NVSDK_NGX_Resource_VK output = NVSDK_NGX_Create_ImageView_Resource_VK(out_view, out, range, f.color_format, f.width,
                                                                          f.height, true);
    NVSDK_NGX_VK_DLSSG_Eval_Params ep{};
    ep.pBackbuffer = &back, ep.pDepth = &depth, ep.pMVecs = &motion, ep.pOutputInterpFrame = &output;

    NVSDK_NGX_DLSSG_Opt_Eval_Params op{};
    op.multiFrameCount = (unsigned)count, op.multiFrameIndex = (unsigned)index;
    fg_matrix(op.cameraViewToClip, projection);
    fg_matrix(op.clipToCameraView, clip_to_view);
    fg_matrix(op.clipToPrevClip, clip_to_prev);
    fg_matrix(op.prevClipToClip, prev_to_clip);
    static const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    fg_matrix(op.clipToLensClip, identity);
    op.jitterOffset[0] = f.jitter[0], op.jitterOffset[1] = f.jitter[1];
    op.mvecScale[0] = 1.0f / (float)f.render_w, op.mvecScale[1] = 1.0f / (float)f.render_h;
    const float* v = f.view;   // (rows: the camera's right, up and back axes; the last column its translation)
    op.cameraRight[0] = v[0], op.cameraRight[1] = v[1], op.cameraRight[2] = v[2];
    op.cameraUp[0] = v[4], op.cameraUp[1] = v[5], op.cameraUp[2] = v[6];
    op.cameraFwd[0] = -v[8], op.cameraFwd[1] = -v[9], op.cameraFwd[2] = -v[10];
    op.cameraPos[0] = -(v[0] * v[3] + v[4] * v[7] + v[8] * v[11]);
    op.cameraPos[1] = -(v[1] * v[3] + v[5] * v[7] + v[9] * v[11]);
    op.cameraPos[2] = -(v[2] * v[3] + v[6] * v[7] + v[10] * v[11]);
    op.cameraNear = f.near_plane;
    op.cameraFar = std::isfinite(f.far_plane) && f.far_plane < 1e8f ? f.far_plane : 1e8f;
    op.cameraFOV = f.fov_y;
    op.cameraAspectRatio = (float)f.width / (float)f.height;
    op.colorBuffersHDR = f.hdr;
    op.depthInverted = true, op.cameraMotionIncluded = true;
    op.reset = reset;
    op.mvecsSubrectSize = {f.render_w, f.render_h};
    op.depthSubrectSize = {f.render_w, f.render_h};

    ::mkwvk::rec::boundary(::mkwvk::rec::B_DIRECT);
    const NVSDK_NGX_Result r = NGX_VK_EVALUATE_DLSSG(cmd, g.feature, g.params, &ep, &op);
    note_work(cmd);
    if (NVSDK_NGX_FAILED(r)) {
        fg_fail(g, "an evaluation failed", (unsigned)r);   // (once: no retry each frame)
        return false;
    }
    return true;
}

void dlss_fg_let_go() {
    FgState& g = fgs();
    if (!g.closed.load(std::memory_order_acquire)) return;
    std::lock_guard lk(g.mu);
    if (!g.feature && !g.params && g.old.empty()) return;
    std::vector<NVSDK_NGX_Handle*> features;
    if (g.feature) features.push_back(g.feature);
    for (const auto& o : g.old) features.push_back(o.first);   // (made for another size, waiting their presents: now too)
    auto retired = g.retiring = std::make_shared<std::atomic<bool>>(false);
    temporal_later([features, params = g.params, retired] {
        for (NVSDK_NGX_Handle* f : features) NVSDK_NGX_VULKAN_ReleaseFeature(f);
        if (params) NVSDK_NGX_VULKAN_DestroyParameters(params);
        retired->store(true, std::memory_order_release);
    });
    g.feature = nullptr, g.params = nullptr;
    g.old.clear();
}

void dlss_fg_close() {
    // ((Triforce) NVIDIA DLSS frame generation through NGX (Linux) kept its feature to the process's end: made no more from
    // here, and what was made is let go by the recording thread (dlss_fg_let_go, each present), freed once the GPU is done
    // with every frame that used it, the ones recorded and not yet submitted too (temporal_later). Left made, the process
    // ended with frames that used it still on the GPU while NGX's library let its memory go as it was unloaded, as DLSS 5's
    // did (dlss_nr_close). Waited for while frames come, 2 s at most, and 0.5 s with none presented; its lock is tried,
    // never waited for: a recording thread stalled in NGX leaves it to the process's end)
    if (!fg_allowed()) return;
    FgState& g = fgs();
    if (g.closed.exchange(true)) return;
    enum class Seen { busy, settled, made };
    const auto look = [&g] {
        std::unique_lock lock(g.mu, std::try_to_lock);
        if (!lock.owns_lock()) return Seen::busy;
        if (!g.feature && g.old.empty() && g.params) {   // (no frame uses them: a frame's command buffer reads them only as it is recorded)
            NVSDK_NGX_VULKAN_DestroyParameters(g.params);
            g.params = nullptr;
        }
        return !g.feature && g.old.empty() && (!g.retiring || g.retiring->load(std::memory_order_acquire)) ? Seen::settled
                                                                                                             : Seen::made;
    };
    Seen seen = look();
    if (seen == Seen::settled) return;   // (never made this run, or let go already)
    const auto started = std::chrono::steady_clock::now();
    auto last_present = started;
    uint64_t presents = nr_close_presents.load(std::memory_order_relaxed);
    bool made = seen == Seen::made, done = false, stalled = false;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        seen = look();
        made |= seen == Seen::made;
        if ((done = seen == Seen::settled)) break;
        const auto now = std::chrono::steady_clock::now();
        const uint64_t p = nr_close_presents.load(std::memory_order_relaxed);
        if (p != presents) { presents = p; last_present = now; }
        if (now - last_present >= std::chrono::milliseconds(500)) { stalled = true; break; }
        if (now - started >= std::chrono::seconds(2)) break;
    }
    if (done && !made) return;   // (the lock only busy at first: no feature was there to let go)
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    if (done) logf("vk: NGX DLSS frame generation: let go for the exit (%lld ms, its frames done on the GPU)", (long long)ms);
    else logf("vk: NGX DLSS frame generation: not let go for the exit (%s): left to the process's end",
              stalled ? "no frame presented for 0.5 s" : "its frames not done on the GPU within 2 s");
}

#else  // (no NGX SDK in this build: DLSS is not there)

// ((Triforce) nor DLSS 5: no rows, nothing made, no file looked for)
namespace {
void nr_files_begin() {}
} // namespace
bool dlss_nr_model_offered() { return false; }
bool dlss_nr_closing() { return false; }
void dlss_nr_close() {}
void dlss_nr_idle() {}
bool dlss_nr_pending() { return false; }
bool dlss_nr_chain(VkCommandBuffer, TemporalFrame&, bool, TemporalImage&) { return false; }
bool dlss_nr_offered() { return false; }
dlss_nr::Issue dlss_nr_check(bool) { nr_issue_set(dlss_nr::Issue::not_built); return dlss_nr::Issue::not_built; }
void dlss_nr_retry() { nr_issue_set(dlss_nr::Issue::not_built); }
bool dlss_built() { return false; }
const TemporalEngine* dlss_engine() { return nullptr; }
bool dlss_feature_quality() { return false; }
void dlss_probe() {}
void dlss_instance_extensions(std::vector<const char*>&, const std::vector<VkExtensionProperties>&) {}
void dlss_device_extensions(std::vector<const char*>&, const std::vector<VkExtensionProperties>&) {}
bool dlss_fg_available() { return false; }
bool dlss_fg_failed() { return false; }
int dlss_fg_max_frames() { return 0; }
const char* dlss_fg_version() { return ""; }
bool dlss_fg_frame(VkCommandBuffer, const DlssFgFrame&, int, int, VkImage, VkImageView) { return false; }
void dlss_fg_let_go() {}
void dlss_fg_close() {}

#endif

// (Triforce, 11-22, the performance audit's PRESENT-36, after Source A's and Source B's) The card's video memory for the
// DLSS model row's CNN rule, 0 while the rule is off: RX_VK_DLSS_CNN_VRAM=1 turns it on (Source A has it on for every card
// under 7 GB; Source B has the same rule behind a switch that is off, for preset E's ghosting and because NVIDIA marks it
// deprecated: here off, as there, until the owner has looked at the picture). RX_VK_TEST_CARD_MB plays a smaller card
uint64_t dlss_cnn_vram() {
    static const bool on = env_switch("RX_VK_DLSS_CNN_VRAM") == 1;
    return on ? device_vram_bytes() : 0;
}

} // namespace mkwvk
