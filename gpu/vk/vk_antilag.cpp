// (hookshot) AMD Anti-Lag 2 through VK_AMD_anti_lag, without AMD's SDK (vk_antilag.h).
//
// While the Insert menu's AMD Anti-Lag 2 row is on (RX_VK_ANTILAG=0 / 1 over it), each frame tells the driver two points of
// its life with vkAntiLagUpdateAMD, both with the frame's index: its input stage after the previous frame's present (where
// NVIDIA Reflex sleeps, vk_reflex.cpp: the driver waits there until the frame should start), and its present stage before
// vkQueuePresentKHR. Off is the game as without it: the driver is told Off once, nothing else is called. The extension is
// enabled whenever the device has it, so the row needs no restart: enabled alone it does nothing.
//
// ((Triforce) 11-24) With frame generation on, the frames are shown by its display thread (vk_framegen.cpp display_main), a set
// of made frames and the game's for each game frame, later than the game thread's next input stage. Each set keeps the game
// frame it was made at (antilag_frame), and only the set's game frame gives that frame's present stage (antilag_present_frame);
// the made frames' presents give none. Before, Anti-Lag 2 was off whenever frame generation was on.
//
// ((Triforce, 12-03) The present thread (present_thread.h) the same way with RX_VK_ANTILAG_THREAD=1: its present of a frame
// comes after the next frame's input stage, so the presenting thread takes the frame's index at the hand-over (antilag_frame)
// and the present thread gives that one. Unset, as before: the present thread stays off while Anti-Lag 2 runs.)
//
// As with Reflex, the input stage stands for the game's simulation start only roughly: OoT simulates on its main thread and
// renders on its presentation thread, and the wait holds the presentation thread, which the main thread waits for.
#include "vk_antilag.h"

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include "vk_menu.h"

namespace mkwvk {

namespace {

// ((Triforce) the driver is called with a.mu let go: the input stage's call is where the driver waits until the frame should
// start, and with the lock held there frame generation's display thread, giving a set's present stage, waited for that whole
// sleep with its presents (measured on an AMD card in the Market with V-Sync's FIFO: the 1% lows 11 % lower with the lock held).
// Turning off is told once, by the last caller out of the driver: need_off, in_flight, off_in_flight)
struct AntiLag {
    bool have_ext = false;
    std::atomic<bool> ready{false};
    VkPhysicalDeviceAntiLagFeaturesAMD feature{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ANTI_LAG_FEATURES_AMD};
    PFN_vkAntiLagUpdateAMD update = nullptr;
    bool active = false;         // (the row wanted at the last look)
    bool need_off = false;       // (active turned false: the driver is told Off once in_flight is back to 0)
    bool off_in_flight = false;  // (a caller is in update(false, nullptr) outside a.mu: later On calls wait for the next frame)
    uint32_t in_flight = 0;      // (On stage calls in vkAntiLagUpdateAMD outside a.mu)
    bool frame_marked = false;   // (this frame's input stage given: its present stage counts)
    uint64_t frame = 0;          // (the frame's index, the same for both its stages)
    uint64_t since = 0;          // ((Triforce) the last index before the row last changed: frames up to it get no present stage)
    uint64_t presented = 0;      // ((Triforce) the last frame given its present stage by the display thread: once each)
    std::mutex mu;
};
AntiLag& al() {
    static AntiLag a;
    return a;
}

bool wanted() {
    static const char* e = getenv("RX_VK_ANTILAG");
    return (e && *e ? atoi(e) : opts.antilag) > 0;
}

/// The mode to the driver, with one of the frame's stages or none (the mode alone)
void update(bool on, const VkAntiLagPresentationInfoAMD* stage) {
    VkAntiLagDataAMD d{VK_STRUCTURE_TYPE_ANTI_LAG_DATA_AMD};
    d.mode = on ? VK_ANTI_LAG_MODE_ON_AMD : VK_ANTI_LAG_MODE_OFF_AMD;
    d.maxFPS = 0;   // (no limit of its own: the game's frame rate cap paces)
    d.pPresentationInfo = stage;
    al().update(dev.device, &d);
}

/// With a.mu held: the row on, and the extension and its feature (frame generation too, (Triforce) 11-24: the display thread's
/// presents give their set's game frame). Turning off marks need_off: the last caller out of the driver tells it Off once,
/// outside a.mu (take_off, send_off). While that Off call is out, On calls wait for the next frame, so none overtakes it
bool on() {
    AntiLag& a = al();
    if (!a.ready.load(std::memory_order_relaxed) || a.off_in_flight) return false;
    const bool want = wanted();
    if (want != a.active) {
        a.active = want, a.need_off = !want, a.frame_marked = false, a.since = a.frame;
        logf("vk: AMD Anti-Lag 2: %s", want ? "on" : "off");
    }
    return want;
}
/// With a.mu held: the one Off call claimed, once no On stage call and no Off call before it is out
bool take_off() {
    AntiLag& a = al();
    if (a.active || !a.need_off || a.in_flight || a.off_in_flight) return false;
    a.need_off = false, a.off_in_flight = true;
    return true;
}
/// The driver told Off, outside a.mu; then a later On may start, strictly after it
void send_off() {
    update(false, nullptr);
    AntiLag& a = al();
    std::lock_guard lk(a.mu);
    a.off_in_flight = false;
}

void stage(VkAntiLagStageAMD s, uint64_t frame) {
    VkAntiLagPresentationInfoAMD p{VK_STRUCTURE_TYPE_ANTI_LAG_PRESENTATION_INFO_AMD};
    p.stage = s, p.frameIndex = frame;
    update(true, &p);
}

}  // namespace

void antilag_device_extensions(std::vector<const char*>& want, const std::vector<VkExtensionProperties>& all) {
    static const char* e = getenv("RX_VK_ANTILAG");
    if (e && !strcmp(e, "-")) return;   // (RX_VK_ANTILAG=-: the extension not even enabled)
    bool have = false;
    for (const auto& x : all) have |= !strcmp(x.extensionName, VK_AMD_ANTI_LAG_EXTENSION_NAME);
    if (!have) return;
    bool listed = false;
    for (const char* w : want) listed |= !strcmp(w, VK_AMD_ANTI_LAG_EXTENSION_NAME);
    if (!listed) want.push_back(VK_AMD_ANTI_LAG_EXTENSION_NAME);
    al().have_ext = true;
}

void antilag_device_features(void**& tail) {
    AntiLag& a = al();
    if (!a.have_ext) return;
    *tail = &a.feature, tail = &a.feature.pNext;
}

void antilag_device_created() {
    AntiLag& a = al();
    if (!a.have_ext) return;
    if (!a.feature.antiLag) {
        logf("vk: AMD Anti-Lag 2: the device does not support it: off");
        return;
    }
    a.update = (PFN_vkAntiLagUpdateAMD)vkGetDeviceProcAddr(dev.device, "vkAntiLagUpdateAMD");
    const bool ok = a.update != nullptr;
    a.ready.store(ok, std::memory_order_release);
    logf("vk: AMD Anti-Lag 2: %s", ok ? "available (VK_AMD_anti_lag)" : "its function is missing: off");
}

bool antilag_available() { return al().ready.load(std::memory_order_acquire); }

thread_local uint64_t antilag_present_frame = kAntiLagThisFrame;

uint64_t antilag_frame() {
    AntiLag& a = al();
    if (!a.ready.load(std::memory_order_acquire)) return 0;
    bool turn_off = false;
    uint64_t f = 0;
    {
        std::lock_guard lk(a.mu);
        if (on() && a.frame_marked) f = a.frame;
        else turn_off = take_off();
    }
    if (turn_off) send_off();
    return f;
}

void antilag_present() {
    AntiLag& a = al();
    if (!a.ready.load(std::memory_order_acquire)) return;
    bool turn_off = false;
    uint64_t f = 0;
    {
        std::lock_guard lk(a.mu);
        if (on()) {
            const uint64_t asked = antilag_present_frame;
            if (asked == kAntiLagThisFrame) f = a.frame_marked ? a.frame : 0;   // (the game's own present, as before)
            // (frame generation's display thread: its set's game frame, once; a made frame's present, or a frame from before
            // the row last changed, none)
            else if (asked && asked > a.since && asked > a.presented) f = asked, a.presented = asked;
            if (f) a.in_flight++;
        } else {
            turn_off = take_off();
        }
    }
    if (turn_off) return send_off();
    if (!f) return;
    stage(VK_ANTI_LAG_STAGE_PRESENT_AMD, f);
    {
        std::lock_guard lk(a.mu);
        --a.in_flight;
        on();
        turn_off = take_off();
    }
    if (turn_off) send_off();
}

void antilag_input() {
    AntiLag& a = al();
    if (!a.ready.load(std::memory_order_acquire)) return;
    bool turn_off = false;
    uint64_t f = 0;
    {
        std::lock_guard lk(a.mu);
        if (on()) a.frame_marked = false, f = ++a.frame, a.in_flight++;
        else turn_off = take_off();
    }
    if (turn_off) return send_off();
    if (!f) return;
    stage(VK_ANTI_LAG_STAGE_INPUT_AMD, f);   // (the driver's wait, when it wants one: a.mu let go, so no present waits on it)
    {
        std::lock_guard lk(a.mu);
        --a.in_flight;
        if (on() && a.frame == f && f > a.since) a.frame_marked = true;
        else turn_off = take_off();
    }
    if (turn_off) send_off();
}

bool antilag_running() {
    AntiLag& a = al();
    std::lock_guard lk(a.mu);
    return on();
}

} // namespace mkwvk
