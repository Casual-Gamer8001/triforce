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
#include "vk_dlss.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#ifndef _WIN32
#include <fcntl.h>   // (wide: a folder's descriptor for NGX)
#endif

#include "dlss_checks.h"
#include "dlss_feature.h"   // ((Triforce, the upscaler audit's UPS-01) the render size the feature is made for)
#include "lab_ab.h"         // ((Triforce, 11-22, PRESENT-38) the lab's "dlssstrict" phases)
#include "upscaler_rows.h"
#include "vk_menu.h"
#include "vk_reactive.h"   // ((Triforce) RX_VK_REACTIVE: the reactive mask)
#include "vk_paths.h"
#include "vk_temporal.h"
#include "vk_texture.h"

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

DlssWhy dlss_why() {
    if (!dlss_built()) return DLSS_NOT_BUILT;
    static const bool env_off = env_switch("RX_VK_DLSS") == 0;
    if (env_off) return DLSS_ENV_OFF;
    const int w = g_why.load(std::memory_order_relaxed);
    return w < 0 ? DLSS_OK : (DlssWhy)w;
}

#ifdef HOOKSHOT_NGX

namespace {

/// NGX and DLSS's feature. The feature is used with the temporal upscaler's lock held; NGX's start (ngx_init) also from the
/// menu's thread (dlss_probe), under mu
struct State {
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
    dlss_checks::PresetSettle settle;   // ((Triforce, 11-21, PRESENT-37) the row's preset, taken once it has held: dlss_checks.h)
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

NVSDK_NGX_Resource_VK resource(const TemporalImage& im, bool write) {
    return NVSDK_NGX_Create_ImageView_Resource_VK(im.view, im.image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}, im.format,
                                                  im.width, im.height, write);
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

/// NGX on this device, once: false when DLSS cannot run here (the reason logged)
bool ngx_init() {
    State& s = st();
    std::lock_guard lk(s.mu);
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

/// DLSS's preset: the DLSS model row's, RX_VK_DLSS_PRESET over it (upscaler_rows.h dlss_preset)
unsigned wanted_preset() {
    static const char* const env = getenv("RX_VK_DLSS_PRESET");
    // ((Triforce, 11-22, the performance audit's PRESENT-36, after Source A's and Source B's) with RX_VK_DLSS_CNN_VRAM=1 the
    // K row on a card under 7 GB asks for preset E, NVIDIA's CNN model (upscaler_rows.h cnn_for_vram); said once)
    const uint64_t vram = dlss_cnn_vram();
    const unsigned preset = upscaler_rows::dlss_preset(opts.dlss_model, env && *env ? env : nullptr, vram);
    static bool told;
    if (!told && vram && preset != upscaler_rows::dlss_preset(opts.dlss_model, env && *env ? env : nullptr)) {
        told = true;
        logf("vk: NVIDIA DLSS: %llu MB of video memory: the K row draws with preset E (RX_VK_DLSS_CNN_VRAM=1)",
             (unsigned long long)(vram >> 20));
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
    const unsigned preset = s.settle.pick(wanted_preset(), s.feature_preset, s.feature != nullptr, texture_frame_no(), settle_frames);
    // (the quality mode the Render resolution row's fixed step asks for (dlss_checks.h mode_wanted; none at Auto and for DLAA):
    // another one makes the feature again though its range still holds the size, once the row has held it as the preset. A
    // feature at 50% or 58% was made in Quality's mode before, the first range that holds those sizes)
    const unsigned wanted = temporal_mode() == upscaler_rows::DLAA ? (unsigned)dlss_checks::ModeAny
                                                                   : (unsigned)dlss_checks::mode_wanted(resolution_scale());
    const unsigned mode_now = s.mode_settle.pick(wanted, s.feature_wanted, s.feature != nullptr, texture_frame_no(), settle_frames);
    const bool other_mode = wanted != dlss_checks::ModeAny && mode_now != s.feature_wanted;
    // ((Triforce, UPS-01) the feature there is takes this frame: its one render size, or any of its range (dlss_feature.h takes)
    const bool same_feature = s.feature && s.feature_ow == ow && s.feature_oh == oh && s.feature_preset == preset &&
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
    else if (s.feature_preset != preset)
        snprintf(why, sizeof why, "preset %c, was %c (the DLSS model row)", upscaler_rows::preset_letter(preset),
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
    }
    // (the DLSS model row's preset for every mode, K by default: NVIDIA's transformer model. 0: NVIDIA's own per mode)
    static_assert(NVSDK_NGX_DLSS_Hint_Render_Preset_K == 11 && NVSDK_NGX_DLSS_Hint_Render_Preset_L == 12 &&
                  NVSDK_NGX_DLSS_Hint_Render_Preset_M == 13 && NVSDK_NGX_DLSS_Hint_Render_Preset_Default == 0 &&
                  NVSDK_NGX_DLSS_Hint_Render_Preset_E == 5);   // ((Triforce, PRESENT-36) E: upscaler_rows.h kPresetE)
    for (const char* k : {NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality,
                          NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance,
                          NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance,
                          NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraQuality})
        NVSDK_NGX_Parameter_SetUI(s.params, k, preset);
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

bool dlss_built() { return true; }
const TemporalEngine* dlss_engine() { return &kEngine; }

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

#else  // (no NGX SDK in this build: DLSS is not there)

bool dlss_built() { return false; }
const TemporalEngine* dlss_engine() { return nullptr; }
void dlss_probe() {}
void dlss_instance_extensions(std::vector<const char*>&, const std::vector<VkExtensionProperties>&) {}
void dlss_device_extensions(std::vector<const char*>&, const std::vector<VkExtensionProperties>&) {}
bool dlss_fg_available() { return false; }
bool dlss_fg_failed() { return false; }
int dlss_fg_max_frames() { return 0; }
const char* dlss_fg_version() { return ""; }
bool dlss_fg_frame(VkCommandBuffer, const DlssFgFrame&, int, int, VkImage, VkImageView) { return false; }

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
