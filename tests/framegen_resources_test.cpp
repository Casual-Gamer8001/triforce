#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#endif
#define VK_NO_PROTOTYPES
#define VK_USE_64_BIT_PTR_DEFINES 0
#include <vulkan/vulkan.h>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <initializer_list>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)
namespace fixture {
using VmaAllocation = void*;
constexpr int kMaxMult = 8;
// ((Triforce) the GPU's shared memory, for fg_flow.comp's tiles (vk_framegen.cpp flow_tiled_fits): Vulkan's least
struct Device {
    VkDevice device{};
    VkPhysicalDeviceProperties props{};
    bool push_descriptor = true, offscreen = false;
    std::mutex present_mu;
    Device() { props.limits.maxComputeSharedMemorySize = 16384; }
} dev;
struct Options { int framegen = 2; } opts;
auto vkCmdPushDescriptorSetKHR = reinterpret_cast<PFN_vkCmdPushDescriptorSetKHR>(uintptr_t(1));
constexpr uint32_t FG_COPY_COMP_SPV[] = {0}, FG_LUMA_COMP_SPV[] = {0}, FG_FLOW_COMP_SPV[] = {0}, FG_FLOW_UNTILED_COMP_SPV[] = {0},
                   FG_MEDIAN_COMP_SPV[] = {0}, FG_SYNTH_COMP_SPV[] = {0}, FG_SCALE_COMP_SPV[] = {0},
                   FG_HALF_COMP_SPV[] = {0}, FG_FINE_FLOW_COMP_SPV[] = {0}, FG_FINE_PICK_COMP_SPV[] = {0},
                   FG_FINE_SYNTH_COMP_SPV[] = {0}, FSR1_EASU_COMP_SPV[] = {0}, FSR1_RCAS_COMP_SPV[] = {0};
namespace dlssg { bool active() { return false; } }
// (the fine vectors (vk_framegen.cpp fine_vectors) or the old way, as RX_VK_FRAMEGEN_FINE chooses: both are run)
bool fine_mode = true;
bool fine_vectors() { return fine_mode; }
constexpr float kFineBias = 0.3f;
struct PresentSourceRect { uint32_t x, y, w, h; };   // ((Triforce, FG-2) vk_present_rect.h's, which the state names)
// ((Triforce, FG-5) the frames' format: RGBA8 here (HDR Native's 10-bit one is tests/test_framegen_amd.py's)
VkFormat frames_format() { return VK_FORMAT_R8G8B8A8_UNORM; }
/* ACTUAL_STRUCTS */
int multiplier() { return opts.framegen; }
// ((Triforce) 12-02: the effective row; the options row here, or the row the case says (Auto over a multiplier's sets))
int row_now = 0;
int framegen_row_now() { return row_now ? row_now : opts.framegen; }
// ((Triforce) RX_VK_FG_ZERO_COPY: the ring of the game's frames, as the case says)
bool zero_copy = false;
bool zero_copy_wanted() { return zero_copy; }
int display_refresh_mhz() { return 60000; }
void logf(const char*, ...) {}
struct Object { char kind; uint64_t parent; };
std::map<uint64_t, Object> live;
uint64_t serial = 0;
int attempts = 0, fail_at = 0, barriers = 0, waits = 0;
bool idle = true, submitted = false;
bool fails() { return ++attempts == fail_at; }
uint64_t allocate(char kind, uint64_t parent = 0) { live[++serial] = {kind, parent}; return serial; }
void release(uint64_t handle, char kind) {
    if (!handle) return;
    CHECK(live.count(handle) && live.at(handle).kind == kind);
    CHECK(!submitted || idle);
    for (const auto& [id, obj] : live) { (void)id; CHECK(obj.parent != handle); }
    live.erase(handle);
}
VkResult vkCreateDescriptorSetLayout(VkDevice, const VkDescriptorSetLayoutCreateInfo*, const VkAllocationCallbacks*, VkDescriptorSetLayout* p) {
    *p = 0; if (fails()) return VK_ERROR_OUT_OF_DEVICE_MEMORY; *p = allocate('D'); return VK_SUCCESS;
}
VkResult vkCreatePipelineLayout(VkDevice, const VkPipelineLayoutCreateInfo* info, const VkAllocationCallbacks*, VkPipelineLayout* p) {
    *p = 0; if (fails()) return VK_ERROR_OUT_OF_DEVICE_MEMORY; *p = allocate('L', *info->pSetLayouts); return VK_SUCCESS;
}
VkResult vkCreateShaderModule(VkDevice, const VkShaderModuleCreateInfo*, const VkAllocationCallbacks*, VkShaderModule* p) {
    *p = 0; if (fails()) return VK_ERROR_OUT_OF_DEVICE_MEMORY; *p = allocate('M'); return VK_SUCCESS;
}
VkResult vkCreateComputePipelines(VkDevice, VkPipelineCache, uint32_t count, const VkComputePipelineCreateInfo* info,
                                  const VkAllocationCallbacks*, VkPipeline* p) {
    CHECK(count == 1); const bool fail = fails();
    // Vulkan may return owned pipeline handles together with an error: cleanup must inspect the output.
    *p = allocate('P', info->layout); return fail ? VK_ERROR_OUT_OF_DEVICE_MEMORY : VK_SUCCESS;
}
void vkDestroyPipeline(VkDevice, VkPipeline h, const VkAllocationCallbacks*) { release(h, 'P'); }
void vkDestroyPipelineLayout(VkDevice, VkPipelineLayout h, const VkAllocationCallbacks*) { release(h, 'L'); }
void vkDestroyDescriptorSetLayout(VkDevice, VkDescriptorSetLayout h, const VkAllocationCallbacks*) { release(h, 'D'); }
void vkDestroyShaderModule(VkDevice, VkShaderModule h, const VkAllocationCallbacks*) { release(h, 'M'); }
VkResult vkCreateSampler(VkDevice, const VkSamplerCreateInfo*, const VkAllocationCallbacks*, VkSampler* p) {
    *p = 0; if (fails()) return VK_ERROR_OUT_OF_DEVICE_MEMORY; *p = allocate('S'); return VK_SUCCESS;
}
void vkDestroySampler(VkDevice, VkSampler h, const VkAllocationCallbacks*) { release(h, 'S'); }
bool create_image(const VkImageCreateInfo&, VkImage& image, VmaAllocation& memory) {
    if (fails()) return false;
    image = allocate('I'); memory = reinterpret_cast<void*>(uintptr_t(allocate('A'))); return true;
}
void destroy_image(VkImage image, VmaAllocation memory) { release(image, 'I'); release(uintptr_t(memory), 'A'); }
VkResult vkCreateImageView(VkDevice, const VkImageViewCreateInfo* info, const VkAllocationCallbacks*, VkImageView* p) {
    *p = 0; if (fails()) return VK_ERROR_OUT_OF_DEVICE_MEMORY; *p = allocate('V', info->image); return VK_SUCCESS;
}
void vkDestroyImageView(VkDevice, VkImageView h, const VkAllocationCallbacks*) { release(h, 'V'); }
void device_wait_idle_locked() { idle = true; ++waits; }
void to_general(VkCommandBuffer, VkImage image) { CHECK(image && live.count(image)); ++barriers; }
/* ACTUAL_FUNCTIONS */

void clear_model() {
    CHECK(live.empty()); fg.init = fg.failed = false; fg.w = fg.h = 0; fg.mult = 0;
    fg.have_prev = false; fg.recorded = nullptr; fg.nearest = fg.linear = 0;
    fg.copy = fg.luma = fg.flow = fg.median = fg.synth = {};
    fg.half = fg.fine_flow = fg.fine_pick = fg.fine_synth = {};
    fg.cur = fg.next_set = 0; fg.jobs.clear();
    for (int i = 0; i < 2; ++i) fg.lumas[i] = fg.flows[i] = fg.halfs[i] = fg.fines[i] = {};
    for (auto& frame : fg.frames) frame = {};
    fg.frame_ring = fg.set_frames = 0, fg.auto_sets = false, fg.prev_ring = -1, row_now = 0;
    for (auto& set : fg.sets) { set.busy = false; for (auto& image : set.frame) image = {}; }
    scale.init = scale.failed = false; scale.pipe = scale.easu = scale.rcas = {}; scale.linear = scale.nearest = 0;
    attempts = fail_at = barriers = waits = 0; submitted = false; idle = true;
}
void inspect_disabled() {
    CHECK(fg.failed && !framegen_on()); CHECK(live.empty());
    const int before = attempts; CHECK(!init() && attempts == before);
}
int run(const std::string& phase) {
  for (bool fine : {true, false}) {
    fine_mode = fine;
    // ((Triforce) pipelines: copy, luma, flow, median, then the fine vectors' four or fg_synth alone; 4 attempts and 3
    // objects each, then the two samplers. A frame's images: frame, luma, flow, and the fine vectors' half-size luma and
    // vectors; 2 attempts and 3 objects each)
    const int pipes = fine ? 8 : 5, setups = 4 * pipes + 2, per_frame = fine ? 5 : 3;
    clear_model();
    if (phase == "samplers") {
        fail_at = setups - 1; CHECK(!init()); inspect_disabled(); continue;
    }
    if (phase == "all") {
        for (int failure = 1; failure <= setups; ++failure) {
            clear_model(); fail_at = failure; CHECK(!init()); inspect_disabled();
        }
        clear_model(); dev.push_descriptor = false; CHECK(!init() && live.empty()); dev.push_descriptor = true;
    }
    // Every image or view failure at fixed2x and max8x, after successful pipeline setup.
    for (int mult : {2, 8}) for (int failed = 1; failed <= 2 * (2 * per_frame + 3 * mult); ++failed) {
        clear_model(); opts.framegen = mult; CHECK(init() && (int)live.size() == 3 * pipes + 2);
        fail_at = attempts + failed; CHECK(!ensure_size({}, 3440, 1440));
        CHECK(barriers == 0 && !fg.w && !fg.h && !fg.mult && !fg.have_prev && !fg.recorded);
        inspect_disabled();
    }
    // Resize must drain old work before releasing it, then roll back a partially allocated replacement.
    clear_model(); opts.framegen = 2; CHECK(init()); CHECK(ensure_size({}, 1720, 720));
    CHECK((int)live.size() == 3 * pipes + 2 + 3 * (2 * per_frame + 3 * 2) && barriers == 2 * per_frame + 6 && framegen_on());
    CHECK((fg.fine_flow.pipe != 0) == fine && (fg.synth.pipe != 0) == !fine && (fg.fines[1].image != 0) == fine);
    const int count = attempts; CHECK(ensure_size({}, 1720, 720) && attempts == count);
    submitted = true; idle = false; fail_at = attempts + 8;
    CHECK(!ensure_size({}, 3440, 1440)); CHECK(waits == 2 && idle);
    CHECK(!fg.w && !fg.h && !fg.mult && !fg.have_prev && !fg.recorded); inspect_disabled();
    // ((Triforce) RX_VK_FG_ZERO_COPY: the ring's other two frames, and at 2x one image a set (the game's frame shown from the
    // ring); Auto's sets the multiplier's, made again when the row goes between the two; the ring's frames not made: the
    // copies of before, each set the multiplier's; anything else not made: off, as before)
    zero_copy = true;
    clear_model(); opts.framegen = 2; CHECK(init()); CHECK(ensure_size({}, 1720, 720));
    CHECK(fg.frame_ring == 4 && fg.set_frames == 1 && !fg.auto_sets && fg.prev_ring == -1);
    CHECK((int)live.size() == 3 * pipes + 2 + 3 * (2 * per_frame + 2 + 3 * 1) && barriers == 2 * per_frame + 2 + 3);
    for (auto& set : fg.sets) CHECK(set.frame[0].image && !set.frame[1].image && set.game_ring == -1);
    int made_at = attempts; CHECK(ensure_size({}, 1720, 720) && attempts == made_at);   // (the same row: kept)
    row_now = 1; CHECK(ensure_size({}, 1720, 720) && attempts > made_at);              // (Auto, two places: made again)
    CHECK(fg.frame_ring == 4 && fg.set_frames == 2 && fg.auto_sets);
    for (auto& set : fg.sets) CHECK(set.frame[0].image && set.frame[1].image);
    made_at = attempts; CHECK(ensure_size({}, 1720, 720) && attempts == made_at);
    row_now = 0; CHECK(ensure_size({}, 1720, 720) && fg.set_frames == 1 && !fg.auto_sets);
    drop_size(), drop_setup();   // (all let go: the next case starts from nothing)
    for (int ring_image = 0; ring_image < 2; ++ring_image) for (int step = 1; step <= 2; ++step) {
        clear_model(); opts.framegen = 2; CHECK(init());
        fail_at = attempts + 2 * 2 * per_frame + 2 * ring_image + step;   // (the pair's frames, then the ring's two: 2 attempts each)
        CHECK(ensure_size({}, 1720, 720) && !fg.failed);
        CHECK(fg.frame_ring == 2 && fg.set_frames == 2 && !fg.frames[2].image && !fg.frames[3].image);
        CHECK((int)live.size() == 3 * pipes + 2 + 3 * (2 * per_frame + 3 * 2));
        drop_size(), drop_setup();
    }
    clear_model(); opts.framegen = 2; CHECK(init()); fail_at = attempts + 2 * 2 * per_frame + 4 + 1;   // (a set's image)
    CHECK(!ensure_size({}, 1720, 720)); CHECK(!fg.w && !fg.mult && fg.frame_ring == 0); inspect_disabled();
    zero_copy = false;
  }
  if (phase == "samplers") return 0;
    // The independent scale setup must also release each partial pipeline/sampler on failure.
    for (int failure = 1; failure <= 5; ++failure) {
        clear_model(); fail_at = failure; CHECK(!init_scale() && scale.failed && live.empty());
    }
    std::puts("PASS: framegen setup/image rollback, checked samplers, no stale size, queue drain and direct fallback gate");
    return 0;
}
}
int main(int argc, char** argv) { return fixture::run(argc > 1 ? argv[1] : "all"); }
