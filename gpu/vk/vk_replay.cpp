// The NVN replay on Vulkan: the game's recorded command buffers (host/nvn_native.c, records in rx_nvn.h) at each
// submit, recorded into a Vulkan command buffer and submitted with the next value of a timeline semaphore (the NVN
// fences); and the window presents.
//
// Each recording has two command buffers: the replay's, and one submitted right before it that texture uploads and
// new images' layout changes go to (vk_texture.cpp), so no pass has to end for them. The stream's memory writes
// happen on the GPU timeline: guest memory is shared with the GPU, so a CPU write at replay time would reach draws
// recorded before it. Uniform updates (UPDATE_UB) are written at the end of their recording, and the draws after
// one bind a copy of the range with it in (ub_overlay), so a pass need not end for them either.
//
// Without a window (HOS_HEADLESS) presents render into an image of their own; RX_VK_SHOTS=<dir> writes every
// RX_VK_SHOT_EVERY-th one (default 300) there as a PNG.
#include <algorithm>
#include <sys/stat.h>
#include <atomic>
#include <chrono>
#include <cerrno>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <exception>
#include <thread>
#include <string>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <shared_mutex>   // (RX_VK_SEG_EARLY: ub_grow_mu)

#include "vk_dlssg.h"
#include "vk_n64.h"   // ((Triforce, N64 Classic) its frame rate for the host: HOS_OPT_N64_FPS)
#include "colour_vision.h"   // ((Triforce) the Colour vision correction row: the picture to vk_framegen.cpp framegen_scale)
#include "cpu_count.h"   // ((Triforce, 11-22, OS-49) the threads to size by: HOS_SIM_CPU
#include "sim_gpu.h"     // ((Triforce, 11-22, OS-49) RX_VK_SIM_GPU_SLOW, a lab switch: a slower GPU, sim_burn
#include "occ_lean.h"    // ((Triforce, 11-22, DESC-82) the occlusion proxies' census's line, status_tick
#include "shaders/sim_gpu_burn_comp_spv.h"
#include "vk_temporal.h"
#include "vk_rt.h"   // ((Triforce, 12-08) the Ray tracing rows: once a present)
#include "vk_fsr3_inputs.h"   // (the camera jitter while AMD FSR 3.1 upscales)
#include "status_line.h"
#include "stall_watch.h"   // (Triforce: the frame times and the stall lines, status_tick)
#include "lab_ab.h"        // (Triforce, lab: in-run A/B phases and delay sites, RX_VK_LAB_AB)
#include "ub_batch.h"      // ((Triforce, 11-22, SYNC-21) a recording's uniform updates as copies of many regions, RX_VK_UB_BATCH)
#include "occ_answer.h"    // (Triforce: samples-passed reports from occlusion queries, RX_VK_OCC_QUERY)
#include <cstdarg>
#include "present_hold.h"  // (Triforce: the hold of the last picture, do_present)
#include "present_smooth.h"   // (Triforce: Frame pacing on the plain present, RX_VK_PACE_SMOOTH: present_image)
#include "present_thread.h"   // (Triforce: the present thread, RX_VK_PRESENT_THREAD: present_image)
#include "vk_xr.h"   // (Triforce VR: the renderer's table, the present's copy for the headset)
#include "radial_menu.h"   // ((Triforce) the radial menus' table: fill_replay_table
#include "vk_reflex.h"
#include "vk_antilag.h"
#include "vk_draw.h"
#include "vk_dump.h"
#include "vk_paths.h"   // (game_module_path: the frame trace beside the game)
#include "file_writers.h"   // ((Triforce, handoff §8) the writes of threads of their own, and the process's end)
#include "vk_gprof.h"
#include "vk_framegen.h"
#include "vk_menu.h"
#include "reshade/fx_runtime.h"   // ((Triforce) the ReShade preset row's: chosen at the start, its work collected at each present)
#include "vk_jobs.h"
#include "helper_spin.h"   // (Triforce: the helper threads' spin for work and the replay thread's for a segment, RX_VK_HELPER_SPIN_US)
#include "vk_shader.h"
#include "vk_state.h"
#include "vk_texture.h"
#include "vk_xfer.h"
#include "vk_present_rect.h"
#include "vk_present_trace.h"
#include "fps_cap.h"   // (the Game frame rate cap's Monitor's rate, for the host)
#include "vk_pace.h"   // (Triforce: who holds a frame to that cap, for the host)
#include "replay_threads.h"   // (the Replay helper threads row's Automatic)
#include "stream_order.h"     // (Triforce: the temporal hooks in stream order with the helper threads)
#include "barrier_rules.h"    // (Triforce: a part's split inside a pass, an event's write held, the held submits)
#include "tail_early.h"       // (Triforce: the early tail's rules, Start next frame early)
#include "pass_barrier.h"     // (Triforce: the pass barrier's game mode, which RX_VK_EVENT_BARRIER follows when unset)
#include "replay_prio.h"      // (Triforce: the replay's priority while it records, RX_VK_REPLAY_PRIO: ReplayPin)
#include "gpu_busy.h"         // ((Triforce, 11-23) the recordings' GPU time as the union of their intervals: ts_dyn_present)
#include "replay_pin.h"       // (Triforce: the soft pin where the cores are of more than one kind, RX_VK_REPLAY_PIN_SOFT: ReplayPin)
#include "mesh_ahead.h"       // (Triforce: a run of indirect mesh draws, RX_VK_MESH_AHEAD: mesh_ahead_note)
#include "gate_wait.h"        // (Triforce: a submission that begins with a wait for the CPU's signal, RX_VK_GATE_WAIT_MS: submit_q)
#include "wait_hold.h"        // ((Triforce, 11-22, THREAD-11) a fence wait's hold for stopped work: counted, RX_VK_WAIT_HOLD_PAUSE_US: wait)
#include "page_marks.h"       // ((Triforce, 11-22, THREAD-25) an invalidate with nothing to wait for, RX_VK_INVALIDATE_QUICK: invalidate_quick)
#include "async_rules.h"      // (Triforce: the replay thread's rules, RX_VK_ASYNC=1: the capture at a signal, the present's drain)
#include "wb_rec_wait.h"      // (Triforce, wp20: a wait for a write-back, by its writer's recording: vk_timeline_wait)
#include "readback_late.h"    // ((Triforce, 11-22, SYNC-19) ranges read back without their write-back's wait, RX_VK_READBACK_LATE)
#include "present_mode.h"   // ((Triforce) Threaded rendering's acquire ahead: not under FIFO, acquire_ahead_threaded)
#include "settle_gate.h"      // ((Triforce, 11-22, SYNC-29) a read looks at the stopped queues only after a new CPU signal, RX_VK_SETTLE_GATE)
#include "release_queue.h"    // ((Triforce, 11-22, MEM-85) texture and program releases queued for the replaying thread, RX_VK_RELEASE_QUEUE)
#include "frame_trace.h"      // (Triforce, wp20: the frame trace's split of each frame, status_tick)
#include "segment_plan.h"     // (Triforce: the early segments' count and boundaries, RX_VK_SEG_EARLY)
#include "cxx_escape.h"       // ((Triforce) the replay's threads: their exceptions said, a start that fails at the commit limit stops as out of memory)

#include "vk_internal.h"
#include "vk_renodx.h"
#include "hold_gpu.h"   // (sync_watch's rule for queues stopped past hold_ms)
#include "submit_retry.h"   // (a submit refused for want of memory made again)
#include "shader_recompiler/backend/spirv/mma_layout.h"   // ((Triforce) graphics_table_loads, mesh_fallback_pages: replay_start)
#include "vk_programs.h"   // ((Triforce) the programs' life, RX_VK_LOAD=create
#include "startup_guard.h"   // ((Triforce, 12-08) HOS_OPT_STARTUP_OVER: the title's guard, host/startup_guard.c
#include "vk_work.h"   // (after the others: counts the commands that do GPU work, for full_barrier)

namespace mkwvk {
int late_gpu_mode_shared();   // ((Triforce, 12-04) vk_memory.cpp: RX_VK_LATE_GPU's mode, for occ_init's default)
extern std::atomic<bool> movie_networks_slow;   // (vk_draw.cpp: the movie networks left out, issue 109)
int64_t presents_now;   // (the presents so far, for SlowWatch)
void memory_bind_counts(uint64_t* written, uint64_t* guest);   // (vk_memory.cpp)
// ((Triforce, 12-03) One frame ahead (host/nvn_native.c HOS_SYNC_AHEAD_LR) only where it is safe: the game writes its next frame's
// data while the GPU draws the frame before, which the captures keep from the GPU's reads, but a read binding given guest memory
// itself (a pool with no mirror yet, a piece left in guest memory: memory_bind_counts' guest count) reads what the CPU holds at
// the GPU's time. At his save's Lake Hylia arrival, the new area's pools not mirrored yet for a few seconds, the water's
// brightness stepped every frame for ~4 s (43 cell blinks against 2 for v0.9.1). So the game waits for its own frame, as
// before, until kAheadQuiet presents have gone by with no such binding. RX_VK_AHEAD_QUIET=<presents> (0: always ahead)
std::atomic<int64_t> ahead_guest_present{0};
void ahead_present_note(int64_t presents) {
    static uint64_t last = 0;
    uint64_t w = 0, g = 0;
    memory_bind_counts(&w, &g);
    if (g != last) last = g, ahead_guest_present.store(presents, std::memory_order_relaxed);
}
int ahead_ok() {
    static const int64_t quiet = getenv("RX_VK_AHEAD_QUIET") ? std::max(0, atoi(getenv("RX_VK_AHEAD_QUIET"))) : 8;
    static std::atomic<int64_t> yes{0}, no{0}, said{0};
    const bool ok = !quiet || presents_now - ahead_guest_present.load(std::memory_order_relaxed) > quiet;
    (ok ? yes : no).fetch_add(1, std::memory_order_relaxed);
    if (presents_now - said.load(std::memory_order_relaxed) >= 3000) {
        said.store(presents_now, std::memory_order_relaxed);
        logf("vk: one frame ahead (HOS_SYNC_AHEAD_LR): %lld of the game's waits went one frame ahead, %lld waited for their own "
             "frame (a binding read guest memory itself in the last %lld presents; RX_VK_AHEAD_QUIET)",
             (long long)yes.exchange(0), (long long)no.exchange(0), (long long)quiet);
    }
    return ok;
}
void recorder_auto(bool on) { rec::g_auto_thread = on; }
bool vk_ft_on() {
    static const int64_t from = getenv("RX_VK_FT") ? atoll(getenv("RX_VK_FT")) : -1;
    static const int64_t n = getenv("RX_VK_FT_N") ? atoll(getenv("RX_VK_FT_N")) : 8;
    return from >= 0 && presents_now >= from && presents_now < from + n;
}
void vk_ft(const char* fmt, ...) {
    char line[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    const double ms = (double)(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() %
                               100000000000ll) / 1e6;
    logf("vk: ft %.3f %s", ms, line);
}
void hang_watch_start();   // (EvilOOT, vk_hangdump.cpp: RX_VK_HANG_DUMP)
void gpu_hang_watch_start();   // (below: a GPU that stops finishing work, reported and ended)
int display_refresh_mhz();   // (vk_main.cpp: the window's display, mHz; 0 when not known)
int memory_demote_trial(uint64_t* lo);   // (Triforce, vk_memory.cpp: a pool's trial in guest memory under way, its phase; for the stall line)
void memory_import_stats(int64_t* imports, int64_t* ns);   // (Triforce, vk_memory.cpp: the pools imported where bound; the stall line)
void program_cache_stats(int64_t* draw_reads, int64_t* draw_read_ns, int64_t* ahead_taken);   // (Triforce, vk_shader.cpp: the stall line)
int64_t texture_uploads_later();   // (Triforce, vk_texture.cpp: uploads left for the next frame; the stall line)
void texture_reupload_early();     // (Triforce, vk_texture.cpp: the textures the CPU keeps rewriting, before the segments)
int64_t texture_split_parts();     // (Triforce, vk_texture.cpp: parts of layered textures' first uploads; the stall line)
int64_t draw_view_lookups();       // (Triforce, vk_draw.cpp: texture views resolved anew; the stall line)
void program_pick_stats(int64_t* lock_ns, int64_t* codes_ns, int64_t* inline_n, int64_t* inline_ns);   // (Triforce, vk_shader.cpp)
void dispatch_split_stats(int64_t* pick_ns, int64_t* pipe_ns, int64_t* ready, int64_t* made);   // ((Triforce, test19) vk_draw.cpp)
void pipeline_ahead_stats(int64_t* first, int64_t* ahead, int64_t* by_order, int64_t* links, int64_t* libs);   // ((Triforce, wp18) vk_draw.cpp)
void readahead_wait_stats(int64_t* waits, int64_t* wait_ns);   // ((Triforce, test19) vk_shader.cpp)
void program_read_stats(int64_t* waits, int64_t* wait_ns, int64_t* relock_ns);   // ((Triforce) vk_shader.cpp, program_read_once.h)
void program_order_stats(int64_t* unnamed, int64_t* let_go, int64_t* ahead, int64_t* order_taken);   // ((Triforce) vk_shader.cpp, program_order.h)
void texture_create_stats(int64_t* made, int64_t* made_ns, int64_t* later);   // (Triforce, vk_texture.cpp: the stall line)
void vma_image_stats(int64_t* images, int64_t* images_ns, int64_t* targets, int64_t* targets_ns);   // (Triforce, vk_vma.cpp)
int memory_bg_importing();   // (Triforce, vk_memory.cpp: imports the background thread is making now; the stall line)
void memory_import_churn(int64_t* given_back, int64_t* ahead_sent);   // (Triforce, vk_memory.cpp: the stall line)
void memory_bind_counts(uint64_t* written, uint64_t* guest);   // (Triforce, vk_memory.cpp: the early tail's counts, tail_seen)
bool menu_row_at_start(const char* env_name, const char* ini_key_name, bool def, int since);   // (vk_draw.cpp: a row at the start)
int swapchain_present_mode();   // ((Triforce) vk_main.cpp: the swapchain's present mode, present_mode.h's numbers; -1 none)
bool mesh_ahead_enabled();   // (Triforce, vk_draw.cpp: RX_VK_MESH_AHEAD, mesh_ahead.h)
struct CondNote { int64_t present; uint64_t addr, x, y; int mode; bool on; };   // (the last render conditions, for a dark frame)
CondNote cond_ring[1 << 15];
uint32_t cond_ring_at = 0;
void memory_part_submitted(uint64_t seq);   // ((Triforce, 11-28) vk_memory.cpp: a part's batch of write-backs by its number
uint64_t memory_wb_part_seq(uint64_t guest, uint64_t size, uint64_t value);   // (and the part that wrote a range back)
bool memory_part_rb_write();   // ((Triforce, 11-29) and whether this part writes back a page the CPU reads back
namespace {

// ---- submissions: a timeline semaphore; value n = the n-th submit done ----
VkSemaphore timeline = VK_NULL_HANDLE;
// ---- (hookshot) recordings by number: a second timeline, signalled at the end of every recording with its number, and the
// recording each submission was finished in. The timeline above is signalled only as far as no older submission is stopped
// at a wait, and every NVN queue's submissions share its numbers: a fence taken on one queue waited for the other queues'
// stopped work too, and a wait for it forced that work past the waits it stopped at (OoT's presentation work run ahead of
// the scene work it waits for: a frame of the fog, haze and sun shafts of the frame before). NVN's fences are per queue: a
// wait for one is a wait for that queue's work, here for the recordings it was finished in. RX_VK_PER_QUEUE_FENCES=0: as
// before ----
VkSemaphore rec_timeline = VK_NULL_HANDLE;
uint64_t rec_seq = 0;                       // (the recordings submitted so far; replay_mu)
std::vector<uint64_t> rec_open_values;      // (the submissions finished in the recording being made; replay_mu)
std::mutex rec_map_mu;
std::map<uint64_t, uint64_t> value_rec;     // submission value (or a recording's own) -> the recording that finished it
// ((Triforce, wp20) the submissions finished in a recording alone, by the recording they were finished in: value_rec keeps a
// recording's own value at its first part's submit, which a wait for a write-back may not stop at. Noted at the submit that ends
// the recording, not a part's (submit_recording's part). rec_map_mu; wb_rec_wait.h)
::mkwvk::wb_rec_wait::Finished fin_rec;
// ((Triforce, 11-27) the recordings by their own value, the value their write-backs are noted under: the newest part submitted and
// whether it ended the recording, for a readback's wait (readback_rec_wait; wb_rec_wait.h Parts). rec_map_mu)
::mkwvk::wb_rec_wait::Parts rec_parts_by_value;
/// ((Triforce, 11-28) the early tail's two notes for the readbacks (wb_rec_wait.h Parts::Entry scene_seq): passed false, the tail
/// began after the part just submitted (tail_begin); true, it passed its verdict (tail_end). RX_VK_RB_TAIL=0: not noted, the
/// readbacks wait for the tail's end as 0.8.5 did
void rb_tail_note(uint64_t value, bool passed) {
    static const bool on = [] {
        const char* e = getenv("RX_VK_RB_TAIL");
        const bool v = !(e && *e && atoi(e) == 0);
        logf("vk: a readback after an early tail that passed waits for %s (RX_VK_RB_TAIL%s)",
             v ? "the scene's part, not the tail's end" : "the tail's end", v ? "=0: the tail's end" : "=0");
        return v;
    }();
    if (!on || !value) return;
    std::lock_guard mk(rec_map_mu);
    if (passed) rec_parts_by_value.tail_passed(value);
    else rec_parts_by_value.tail_began(value);
}
std::unordered_map<uint64_t, uint64_t> q_last;   // queue -> its last submission's value (sync_order_mu)
std::map<uint64_t, uint64_t> value_queue;   // a submission's value -> its queue (sync_order_mu)
std::atomic<uint64_t> pushed{0};
std::atomic<uint64_t> q_values{0};   // the fence values handed out (a submit or a present takes one each)
thread_local bool tl_submit_held = false;   // (HOS_NVN_HOLD=2: this thread replays a held submit now: mkwvk_submit_held)
// RX_VK_FENCE_POLL_FAST (default on with the ticket; =0 and RX_VK_READBACK_TICKET=0: off): the submissions finished whole (not
// stopped at a wait) on a queue, by value (slot = value & 16383 holds the value), marked once value_rec has their recording: a
// fence poll (a wait of timeout 0) on one of them answers from the recordings' timeline without sync_order_mu, which submit_q
// and present hold for whole replays (the main thread's two nvnSyncWait looks a frame waited ~1.4 ms a frame for it behind the
// Presentation Thread's replay). See wait and invalidate
std::vector<uint64_t> rec_open_qvalues;     // (those of rec_open_values submitted on a queue: value_queue has them; replay_mu)
constexpr uint64_t kWholeSlots = 16384;
std::atomic<uint64_t> whole_val[kWholeSlots];
/// RX_VK_READBACK_TICKET (default 1; 0: off): the fast poll above keeps the readbacks' order it skipped by a ticket: the poll
/// notes the sync_order_mu section in progress, and a CPU readback (invalidate) waits until that section has left, the order the
/// poll's lock gave it. Never the fast poll without it: the CPU's exposure readback then read the write-back state of before the
/// replay in progress, and the scene blew out to white
int readback_ticket() {
    static const int v = getenv("RX_VK_READBACK_TICKET") ? atoi(getenv("RX_VK_READBACK_TICKET")) : 1;
    return v;
}
bool fence_poll_fast_on() {
    static const bool v = readback_ticket() == 1 && !(getenv("RX_VK_FENCE_POLL_FAST") && atoi(getenv("RX_VK_FENCE_POLL_FAST")) == 0);
    return v;
}
::mkwvk::rec::DrainingMutex replay_mu;   // one replay at a time (the game submits from several threads; RX_VK_RECORDER=defer: what
                                         // a thread recorded is drained before another may take it)
/// ((Triforce) RX_VK_REPLAY_PRIO, replay_prio.h: the level a thread is raised to while it replays; 0: none)
int replay_prio_level() {
    static const int v = [] {
        const int l = replay_prio::level(getenv("RX_VK_REPLAY_PRIO"));
        logf("vk: a thread that replays runs at %s priority while it replays (RX_VK_REPLAY_PRIO=0: its own, 1: above normal)",
             l >= replay_prio::kHighest ? "the highest" : l ? "above normal" : "its own");
        return l;
    }();
    return v;
}
// (RX_VK_RECORDER=thread: the recorder thread named, and above normal priority as par_worker_main's threads; (Triforce) at the replay's
// level, RX_VK_REPLAY_PRIO, when that is higher: it makes the calls of a thread raised while it replays)
// RX_VK_RECORDER_PIN (experiment): next = the physical core below the reserved one (the replay thread's: hos_reserved_cpus),
// sibling = the reserved core itself (shares it with the replay thread), or a hex mask; unset: not pinned
const bool rec_thread_hook = (::mkwvk::rec::g_thread_start_hook = [] {
    SetThreadDescription(GetCurrentThread(), L"mkw_vk recorder");
    SetThreadPriority(GetCurrentThread(), replay_prio::own_thread(replay_prio_level()));
    const char* pin = getenv("RX_VK_RECORDER_PIN");
    if (!pin || !*pin) return;
    const uint64_t reserved = host && host->reserved_cpus ? host->reserved_cpus() : 0;
    uint64_t m = 0;
    if (!strcmp(pin, "next")) m = reserved ? reserved >> __builtin_popcountll(reserved) : 0;
    else if (!strcmp(pin, "sibling")) m = reserved;
    else m = strtoull(pin, nullptr, 16);
    const bool ok = m && SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)m) != 0;
    ::mkwvk::logf("vk: RX_VK_RECORDER_PIN=%s: the recorder %s %#llx (reserved %#llx)", pin, ok ? "pinned to" : "NOT pinned, mask",
                  (unsigned long long)m, (unsigned long long)reserved);
}, true);
// (Triforce, lab) RX_VK_LAB_AB's knob norec: in its phases the replay makes its calls directly with the recorder thread on, what the
// recorder gives the frame measured in one run (vk_recorder.h DrainingMutex::enter)
const bool rec_direct_hook = (::mkwvk::rec::g_direct_hook = [] { return lab_ab::on("norec"); }, true);
// ((Triforce) The recorder's hand-off by part (vk_recorder.h): the queue locks tell the recorder when they are taken and let go
// (vk_internal.h QueueMutex; the hook does nothing without the hand-off). ((Triforce, 11-27) The hand-off is no longer Threaded
// rendering's to turn on (rec::g_parts_default left unset): RX_VK_RECORDER_PARTS=1 alone does. The owner's F8 capture (RX 7900 XT,
// AMD FSR 4.1 at 67%, RenoDX, 21:9: black characters, white ferns) and the lab's runs at the Kokiri Forest chest: Threaded rendering
// On drew the 3D with wrong textures, in v0.8.3 as in this build; every piece of it on but the hand-off (RX_VK_RECORDER_PARTS=0), the
// picture right at Off's frame rate (79-80 fps against 80); the hand-off without the render thread (RX_VK_ASYNC=0), a white 3D.
// What in the hand-off draws them wrong is not found yet)
const bool rec_parts_hooks = (::mkwvk::queue_lock_hook = ::mkwvk::rec::queue_lock_event, true);
// ((Triforce) RX_VK_RECORDER_IDLE=wait, and the hand-off by part: the recorder's idle waits on its ring counter. Windows: from
// kernelbase.dll, without linking Synchronization.lib; Linux: host/posix's, a futex)
const bool rec_wait_hooks = [] {
#ifdef _WIN32
    using WaitFn = BOOL(WINAPI*)(volatile VOID*, PVOID, SIZE_T, DWORD);
    using WakeFn = VOID(WINAPI*)(PVOID);
    static WaitFn wait = nullptr;
    static WakeFn wake = nullptr;
    if (const HMODULE k = GetModuleHandleA("kernelbase.dll")) {
        wait = (WaitFn)(void*)GetProcAddress(k, "WaitOnAddress");
        wake = (WakeFn)(void*)GetProcAddress(k, "WakeByAddressSingle");
    }
    if (!wait || !wake) return false;
    ::mkwvk::rec::g_wait_on_address = [](volatile void* a, void* c, size_t n, uint32_t ms) { return wait(a, c, n, ms) != 0; };
    ::mkwvk::rec::g_wake_by_address = [](void* a) { wake(a); };
#else
    ::mkwvk::rec::g_wait_on_address = [](volatile void* a, void* c, size_t n, uint32_t ms) { return WaitOnAddress(a, c, n, ms) != 0; };
    ::mkwvk::rec::g_wake_by_address = [](void* a) { WakeByAddressSingle(a); };
#endif
    return true;
}();
// ((Triforce, 11-22, the performance audit's THREAD-68) the lock census's two calls that need windows.h (lock_census.h has none): a
// thread's own description, which is how the census names waiters and holders, and the name of its reporting thread
const bool lock_census_hooks = (lock_census::g_thread_name = [](char* out, size_t cap) {
#if defined(_WIN32)
    PWSTR w = nullptr;
    if (SUCCEEDED(GetThreadDescription(GetCurrentThread(), &w)) && w) {
        WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap - 1, nullptr, nullptr);
        out[cap - 1] = 0;
        LocalFree(w);
    }
#else
    (void)out, (void)cap;
#endif
}, lock_census::g_report_start = [] { SetThreadDescription(GetCurrentThread(), L"mkw_vk lock census"); }, true);
// (RX_VK_BATCH: see queue_flush_locked)
VkSemaphore batch_tl = VK_NULL_HANDLE;
uint64_t batch_next = 0, batch_flushed = 0;
struct { std::vector<VkCommandBufferSubmitInfo> cbs; uint64_t signal = 0; bool any_signal = false; uint64_t rec = 0; size_t recs = 0; } pend;   // (rec: the recordings' timeline value the held ones reach; recs: how many recordings, RX_VK_BATCH=parts)
// ((Triforce) RX_VK_PEND_HELD, on by default: whether pend holds anything, raised under dev.present_mu after a submit is held and
// lowered by queue_flush_locked once the batch went out. queue_flush_for and queue_flush_poll look at it before the lock and
// return when nothing is held (always, with batching off): every fence wait and progress poll took dev.present_mu to find
// nothing there, behind a present or a late page's fix waiting on the GPU. And a held submit's recording is registered for the
// waiters (value_rec, fin_rec) only once it is in pend with the flag raised: a waiter that finds it then finds it held and
// flushes it. Before, the registration came first, and a waiter could flush nothing and wait for the held signal until the
// next poll, present or cap. RX_VK_PEND_HELD=0: the lock every time and the registration before it, as before; in-run A/B:
// RX_VK_LAB_AB's knob nopendheld)
std::atomic<bool> pend_held{false};
std::atomic<int64_t> st_flush_lockfree{0};   // (flushes that found nothing held without the lock: the batched submits' line)
bool pend_held_on() {
    static const bool env = !(getenv("RX_VK_PEND_HELD") && atoi(getenv("RX_VK_PEND_HELD")) == 0);
    return env && !lab_ab::on("nopendheld");
}
int64_t st_flushes, st_batched_cbs;
enum { FR_OTHER, FR_POLL, FR_WAIT, FR_SLOT, FR_PRESENT, FR_CAP, FR_VALUE, FR_IDLE, FR_COUNT };   // (FR_IDLE: (Triforce, 11-22, SYNC-09))
int64_t st_reason[FR_COUNT];
int flush_reason = FR_OTHER;
std::chrono::steady_clock::time_point pend_since;
// (Triforce) What the stall line reads (stall_watch.h, status_tick), counted where it is spent: the waits for write-backs still
// on the GPU (vk_timeline_wait: the captures' late pages, the reads and bindings of pages put off), the highest timeline value
// handed to the queue and where each present's blit went among them (the queue runs in order: a wait for a value after a blit
// waits for the blit's swapchain image too), the game's fence waits (wait_counted) and the present's own time
struct StallCounts {
    std::atomic<int64_t> wb_wait_ns{0}, wb_waits{0}, wb_behind_present{0};
    std::atomic<int64_t> wb_unsent{0}, wb_unsent_ns{0};   // (those whose value was not on the queue yet when the wait began)
    std::atomic<int64_t> wb_held{0}, wb_held_ns{0};   // ((Triforce, wp20) those that went on after the writer's recording was done,
                                                      //  and that part of them: the timeline held, wb_rec_wait.h)
    // ((Triforce, 11-22, the performance audit's SYNC-122) that part by caller (wb_rec_wait.h Caller): a capture's take, a read
    // of a page put off, a binding of one, and a readback's fallback, which is in none of the counts above)
    std::atomic<int64_t> wb_held_by_ns[::mkwvk::wb_rec_wait::kCallers]{};
    std::atomic<int64_t> qs_bg{0}, qs_bg_ns{0};   // ((Triforce) queue submits made while the background thread imported, their time)
    std::atomic<uint64_t> wb_ahead_max{0};   // (since the stall line's last look: taken with exchange)
    std::atomic<uint64_t> queue_top{0};      // (dev.present_mu: written; read anywhere)
    std::atomic<uint64_t> blit_after[8];     // (the queue's top when each of the last eight blits went to it)
    std::atomic<uint32_t> blits{0};
    std::atomic<int64_t> game_wait_ns{0}, game_waits{0};
    std::atomic<int64_t> present_ns{0};
} stall_ct;
void note_queue_top(uint64_t v) {   // (dev.present_mu held)
    if (v > stall_ct.queue_top.load(std::memory_order_relaxed)) stall_ct.queue_top.store(v, std::memory_order_relaxed);
}
// ---- a submit the driver refused for want of memory: the GPU's work before it waited for and the submit made again
// (submit_retry.h). The replay's vkQueueSubmit2 calls ask submit_again when they are refused, each under dev.present_mu ----
bool submit_retry_on() {
    static const bool on = [] {
        const char* e = getenv("RX_VK_SUBMIT_RETRY");
        const bool v = !(e && atoi(e) == 0);   // (unset is on)
        if (!v) logf("vk: a submit refused for want of memory is dropped, as before (RX_VK_SUBMIT_RETRY=0)");
        return v;
    }();
    return on;
}
/// What a refused submit does before it is made again (dev.present_mu held, so the queue is this thread's): it waits for the
/// GPU's work before it, so nothing in flight holds memory resident. Nothing is destroyed here: under the queue's lock a
/// destroy's boundary could wait on work that waits for this lock. (What the textures could give back at the next present,
/// their idle staging and the reaper's queue, is the memory side's to add)
void submit_give_back(int tried, VkResult res) {
    const auto t0 = std::chrono::steady_clock::now();
    vkQueueWaitIdle(dev.queue);
    static std::atomic<int> told{0};
    if (told.fetch_add(1, std::memory_order_relaxed) < 16)
        logf("vk: a submit refused for want of memory (%d): the GPU's work before it waited for (%.1f ms); made again (try %d "
             "of %d)", (int)res, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(),
             tried + 1, submit_retry::kTries);
}
/// (Triforce) Qualcomm's Adreno driver on Windows answers every submit after Windows has reset a hung GPU (a TDR) with
/// VK_ERROR_INITIALIZATION_FAILED, a result vkQueueSubmit2 may not give, never VK_ERROR_DEVICE_LOST: device_lost() did not
/// run, nothing finished on the GPU any more and none of it counted as sent, so the hang watch saw nothing owed, and the game
/// froze with no report. Nothing sent after it runs: it is a lost device (the replay's submits that fail all come to
/// submit_again, so it is said there, before the caller's own line)
void submit_refused_after_reset(VkResult res) {
    if (res != VK_ERROR_INITIALIZATION_FAILED) return;
    logf("vk: submit failed (%d): taken as a lost device (Qualcomm's driver answers so after Windows resets a hung GPU)",
         (int)res);
    device_lost("the GPU stopped and Windows reset it (a TDR): the driver refuses every submit since "
                "(VK_ERROR_INITIALIZATION_FAILED), and nothing sent to it runs any more");
}
/// A submit vkQueueSubmit2 answered `first` for (dev.present_mu held): made again after submit_give_back while the driver
/// refuses it for want of memory (submit_retry.h); any other answer comes back as it is (a device lost at a later try ends
/// the game here, as at the first)
VkResult submit_again(VkResult first, const VkSubmitInfo2& si, VkFence fence) {
    submit_refused_after_reset(first);
    if (!submit_retry::refused_for_memory((int)first)) return first;
    int tries = 1;
    VkResult last = first;
    const auto again = [&] {
        tries++;
        last = vkQueueSubmit2(dev.queue, 1, &si, fence);
        if (last == VK_ERROR_DEVICE_LOST) device_lost();
        submit_refused_after_reset(last);
        return last;
    };
    const VkResult res = submit_retry::after(first, again, [&](int tried) { submit_give_back(tried, last); },
                                             [] { return submit_retry_on(); });
    if (tries > 1) {
        static std::atomic<int> told{0};
        if (told.fetch_add(1, std::memory_order_relaxed) < 16)
            logf("vk: the refused submit %s on try %d", res == VK_SUCCESS ? "was taken" : "was refused again, dropped", tries);
    }
    return res;
}

/// ((Triforce) vk_texture.h UploadPiece) Each of these command buffers to the queue as a submission of its own, in order:
/// an upload command buffer and the pieces it went on in. dev.present_mu held, and what was held before sent
/// (queue_flush_locked). No fence and no signal of their own: what follows them on the queue (the recording's commands, behind
/// its uploads' last full barrier) is what is waited for, and it is done after them
std::atomic<int64_t> st_alone_submits{0};
void submit_alone_locked(const VkCommandBuffer* cbs, size_t n) {
    for (size_t i = 0; i < n; i++) {
        VkCommandBufferSubmitInfo cb{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
        cb.commandBuffer = cbs[i];
        VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
        si.commandBufferInfoCount = 1;
        si.pCommandBufferInfos = &cb;
        VkSemaphoreSubmitInfo bind_wait;   // (after the memory of the mirrors' new pieces is bound, as every submit: vk_memory.cpp)
        if (memory_mirror_bind_wait(&bind_wait)) si.waitSemaphoreInfoCount = 1, si.pWaitSemaphoreInfos = &bind_wait;
        VkResult res = vkQueueSubmit2(dev.queue, 1, &si, VK_NULL_HANDLE);
        if (res != VK_SUCCESS) res = submit_again(res, si, VK_NULL_HANDLE);   // (refused for want of memory: made again)
        static int failures;
        if (res != VK_SUCCESS && failures++ < 8) logf("vk: the submit of a piece of the uploads failed (%d)", (int)res);
        if (res == VK_ERROR_DEVICE_LOST) device_lost();
    }
    st_alone_submits.fetch_add((int64_t)n, std::memory_order_relaxed);
}
/// What goes alone for a recording whose pieces are r.pieces[from...]: `first` (the command buffer they follow; null: it holds
/// nothing and is not sent), then the pieces that could be ended
void pieces_alone(std::vector<VkCommandBuffer>& alone, VkCommandBuffer first, const std::vector<UploadPiece>& pieces, size_t from,
                  size_t to) {
    if (first) alone.push_back(first);
    for (size_t i = from; i < to; i++)
        if (pieces[i].ended) alone.push_back(pieces[i].cmd);
}

struct Recording {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandPool upload_pool = VK_NULL_HANDLE;   // (its own: a parallel replay's threads record uploads into it while the
                                                  // replay thread records cmd, and a pool is one thread's at a time)
    VkCommandBuffer cmd = VK_NULL_HANDLE, upload = VK_NULL_HANDLE;
    // (a parallel replay's segment: new images' first layout changes, submitted before its uploads. Its own pool: any
    // segment's worker records into the earliest open segment's, while that segment's worker records cmd and upload)
    VkCommandPool init_pool = VK_NULL_HANDLE;
    VkCommandBuffer init = VK_NULL_HANDLE;
    uint64_t value = 0;   // the timeline value its submit signals (reusable once reached)
    int slot = 0;         // its index: the draw path keeps a descriptor pool and stream per recording
    // (its slot comes round again once its own submit is done: a fence of its own. The timeline is signalled as far
    // as no older submission is unfinished (submit_job), and a slot waiting on its value could wait on the replay)
    VkFence fence = VK_NULL_HANDLE;
    bool submitted = false;
    uint64_t batch = 0;   // (RX_VK_BATCH: the batch it went out in, waited for on batch_tl; 0: its own fence)
    bool segment = false;   // (Triforce: a parallel replay's segment last: its GPU time is counted apart too, gpu_time_collect)
    bool seg_unbegun = false;   // ((Triforce) RX_VK_SEG_SETUP_PAR: a segment's slot taken, its command buffers begun by its job)
    // ((Triforce) the pieces its upload command buffer, and a segment's init one, went on in (vk_texture.h UploadPiece): sent
    // before its commands, each a submission of its own, and given back for reuse once the slot's wait is over)
    std::vector<UploadPiece> pieces;
};
// (24: the event waits cut a frame's command buffers into pieces, each with recordings of its own, and with 16 the
// replay waited ~1.5 ms a frame for a slot the GPU still had)
constexpr int kRecordings = 48;   // (test: 24 before; with RX_VK_BATCH the ring came round to held submits once a frame)
Recording recordings[kRecordings];
int recording_index = 0;
// ((Triforce) RX_VK_RECORDER_PARTS: each slot's last part handed to the recorder (rec::post_part's number), and the ring's position
// after its end and submit (rec::slot_begin: its own resets at its reuse without the wait))
uint64_t rec_ticket[kRecordings];
uint64_t rec_end_pos[kRecordings];

/// (a recording slot's last submit done: before it is used again). ((Triforce, 12-03) Returns whether that use was submitted, so
/// its commands ran, the timestamps' ring copy among them: gpu_time_collect asks this, since r.submitted is cleared here. Since
/// v0.7.1 it read r.submitted after this, always false, and the ring was never read: the recordings' GPU time was 0 on every
/// card, and with it the dynamic resolution's clock, the mirrors' demotion trials' baseline and the parallel replay's tuner)
bool recording_wait(Recording& r) {
    // ((Triforce) RX_VK_RECORDER_PARTS: its end and submit made by the recorder, which set r.submitted and r.batch; the waits below
    // are on that submit's fence or batch, and need no more of the recorder: Settled. Without the hand-off: at once, as before)
    if (!rec::wait_part(rec_ticket[r.slot]))   // (unbounded, and never under a queue lock: met, or the replay cannot go on)
        rec::recorder_fatal("a recording slot reused before its part was submitted");
    rec_ticket[r.slot] = 0;
    rec::Settled settled;
    if (!r.submitted) return false;
    if (r.batch) {
        {
            std::lock_guard lk(dev.present_mu);
            if (batch_flushed < r.batch) flush_reason = FR_SLOT, queue_flush_locked();
        }
        VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
        wi.semaphoreCount = 1;
        wi.pSemaphores = &batch_tl;
        wi.pValues = &r.batch;
        vkWaitSemaphores(dev.device, &wi, UINT64_MAX);
        r.batch = 0;
        r.submitted = false;
        return true;
    }
    vkWaitForFences(dev.device, 1, &r.fence, VK_TRUE, UINT64_MAX);
    vkResetFences(dev.device, 1, &r.fence);
    r.submitted = false;
    return true;
}

uint64_t completed() {
    uint64_t v = 0;
    vkGetSemaphoreCounterValue(dev.device, timeline, &v);
    return v;
}
// ---- (test) RX_VK_BATCH=1: the replay's submits held and sent as one vkQueueSubmit2 ----
// On amdgpu every command submission pays for all imported host memory (userptr) again; the replay made ~6 a frame.
// Held submits go out at the next point that needs the GPU's results or the queue's order: a wait, a readback, a
// present, a sparse bind, another submit (queue_flush_locked under dev.present_mu).
// (hookshot) on by default with Mesa's RADV, where it was measured (issue 413: a Radeon 8060S on Bazzite, ~10 -> 30-50 fps, the
// replay's queue submit ~70 -> ~6 ms a frame); elsewhere as before. RX_VK_BATCH=0 / 1: off / on on any driver
// (Triforce) RX_VK_BATCH=parts (barrier_rules.h), off unless set: only a whole submission's recordings are held, and only while the
// game's submit is replayed (submit_job): a part goes at once with those held before it, as do 4 held (RX_VK_BATCH_MAX), and the
// held go when submit_job returns. NX2navi holds its submissions the same way (up to 4, its parts at once). Not the default with
// NVIDIA's driver: there a queue submit is about 10 us, the GPU's early start is what the parts are for, and the submits a game's
// submit sets off are mostly one recording already (its burst), so little is left to join; RX_VK_BATCH=1 holds the parts too
barrier_rules::Batch batch_way() {
    static const barrier_rules::Batch way = [] {
        bool radv = false;
        VkPhysicalDeviceDriverProperties dp{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
        VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        p2.pNext = &dp;
        if (dev.physical) vkGetPhysicalDeviceProperties2(dev.physical, &p2), radv = dp.driverID == VK_DRIVER_ID_MESA_RADV;
        // ((Triforce, 11-24, after Source A's) not by default on a discrete RDNA 4 card (RX 9000, GFX12) on RADV: on an RX 9070 XT
        // the gaps between held submits let the card's clock drop (a median 1715 MHz held, 2589 MHz sent at once) and the frame
        // was a quarter longer, 62 -> 81 fps with them sent at once. RX_VK_BATCH=1 holds them there too)
        const bool rdna4_discrete = radv && dev.props.vendorID == 0x1002 &&
                                    dev.props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU &&
                                    (strstr(dev.props.deviceName, "RX 9") || strstr(dev.props.deviceName, "GFX12"));
        // ((Triforce, 11-24) nor on a GCN 1 to 4 card (RX 400/500, R9 2xx/3xx/Fury: dev.radv_gcn) on RADV: an RX 580 lost 4 fps
        // with them held. Known by the device's facts (vk_vendor.h radv_gcn), not by 64-lane waves, which Vega and RDNA have too)
        const bool gcn = radv && dev.radv_gcn;
        const char* e = getenv("RX_VK_BATCH");
        const barrier_rules::Batch v = barrier_rules::batch_mode(e, radv && !rdna4_discrete && !gcn);
        logf("vk: batched submits %s (RX_VK_BATCH%s)",
             v == barrier_rules::Batch::Parts ? "on for whole submissions, while a game's submit is replayed (parts at once)"
             : v == barrier_rules::Batch::Hold ? "on" : "off",
             e ? "" : rdna4_discrete ? ", off with RADV on a discrete RDNA 4 card" : gcn ? ", off with RADV on a GCN 1 to 4 card"
               : radv ? ", on with RADV" : "");
        return v;
    }();
    return batch_tl != VK_NULL_HANDLE ? way : barrier_rules::Batch::Off;
}
bool batch_on() {
    return batch_way() != barrier_rules::Batch::Off;
}
/// ((Triforce, 11-22, the performance audit's SYNC-09, after Source A's; barrier_rules.h batch_idle) RX_VK_BATCH_IDLE=1: a
/// submit that joins the held batch sends it at once while the GPU is idle. OFF unless set, on every driver
bool batch_idle_on() {
    static const bool on = [] {
        const bool v = barrier_rules::batch_idle_on(getenv("RX_VK_BATCH_IDLE"));
        if (v) logf("vk: RX_VK_BATCH_IDLE=1: a submit that joins the held batch sends it at once when the GPU has finished every "
                    "batch sent (with batched submits, RX_VK_BATCH; nothing is held without them)");
        return v;
    }();
    return on;
}
/// The GPU has finished every batch sent: the batches' timeline has reached the last one flushed (dev.present_mu held)
bool batch_gpu_idle() {
    uint64_t done = 0;
    return vkGetSemaphoreCounterValue(dev.device, batch_tl, &done) == VK_SUCCESS && done >= batch_flushed;
}
thread_local int submit_depth = 0;   // ((Triforce) RX_VK_BATCH=parts: inside submit_job, the replay of a game's submit)
// ((Triforce) RX_VK_SPLIT_BARRIER, maybe_split: how the parts' splits went, logged every 3,600 splits; and the command buffer of the
// last part a pass went on into, for whether its uploads (which have full barriers of their own) ordered it after the part before)
VkCommandBuffer split_carried_cmd = VK_NULL_HANDLE;
std::atomic<int64_t> st_signals_held{0}, st_waits_barred{0};   // (RX_VK_EVENT_BARRIER: signals held, waits given a barrier for one)
int64_t st_split[6];   // (splits; with the rule on; a pass open; nothing recorded at the part's end; went on in the pass; of those, uploads)
void split_count(bool on, bool open, bool quiet, bool held, bool carry) {
    st_split[0]++, st_split[1] += on, st_split[2] += open, st_split[3] += open && quiet && !held, st_split[4] += carry;
    if (st_split[0] % 3600) return;
    logf("vk: a submission's parts (3600 splits): %lld with RX_VK_SPLIT_BARRIER's rule, %lld of them in an open pass, %lld with nothing "
         "recorded at the part's end (no uniform update, write-back or event's write held), %lld went on in the pass behind its "
         "attachments' barrier (%lld of those parts had uploads, whose "
         "full barriers order them after the part before all the same); %lld waits after a signal whose write was held, %lld signals held",
         (long long)st_split[1], (long long)st_split[2], (long long)st_split[3], (long long)st_split[4], (long long)st_split[5],
         (long long)st_waits_barred.load(std::memory_order_relaxed), (long long)st_signals_held.load(std::memory_order_relaxed));
    for (int64_t& k : st_split) k = 0;
    st_waits_barred = 0, st_signals_held = 0;
}
void split_part_submitted(VkCommandBuffer cmd, bool uploads) {
    if (cmd != split_carried_cmd) return;
    split_carried_cmd = VK_NULL_HANDLE;
    st_split[5] += uploads;
}
} // namespace
// ((Triforce) RX_VK_LATE_QUEUE, vk_memory.cpp late_queue_on: the takes' late pages put off to the queue. Before anything goes to it,
// the pending fixes' write-backs waited for (sent already: the GPU reaches them with nothing more submitted) and their pages copied
// again into their captures' buffers, as the take did after its wait. At most 250 ms at a time, 4 times: a submission the event
// ordering holds behind a later one cannot hold the queue's lock for ever (the fix goes in as it is, counted)
uint64_t vk_timeline_signal_sent() { return stall_ct.queue_top.load(std::memory_order_relaxed); }
bool vk_batch_holds() { return batch_on(); }   // ((Triforce, 11-23) vk_memory.cpp late_queue_on: no late pages put off while submits are held)
bool vk_timeline_wait_sent(uint64_t v) {
    if (!timeline) return true;
    for (int i = 0; i < 4; i++) {
        if (completed() >= v) return true;
        VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
        wi.semaphoreCount = 1, wi.pSemaphores = &timeline, wi.pValues = &v;
        const VkResult res = vkWaitSemaphores(dev.device, &wi, 250000000ull);
        if (res == VK_SUCCESS) return true;
        // ((Triforce, 12-06) as late_fix_part_wait: the lost device's exit here, and where it was met)
        const bool lost = res == VK_ERROR_DEVICE_LOST;
        if (lost) logf("vk: the GPU device was lost while write-back %llu was waited for (done %llu)", (unsigned long long)v,
                       (unsigned long long)completed());
        if (res == VK_ERROR_DEVICE_LOST) device_lost();
    }
    return completed() >= v;
}
namespace {
std::atomic<int64_t> st_lq_waits{0}, st_lq_wait_ns{0}, st_lq_timeouts{0};
std::atomic<int64_t> st_lq_part{0}, st_lq_part_ns{0}, st_lq_part_unknown{0};
/// ((Triforce, 11-29, the performance session) RX_VK_LATE_PART (the lab knob latepart): the pending fixes' late pages waited for
/// at the part that wrote them back last (vk_memory.cpp memory_late_fix_part), on the recordings' timeline, not at their value.
/// A recording made in parts signals its value with its last part, and the pages (OoT's exposure meter and its per-frame pool)
/// may be written back parts before it: the value's wait was ~0.8 ms a frame at the owner's settings, the queue's lock held.
/// Their recording was sent whole (the take puts a fix off only then), so no later part of it writes them again, and a part
/// done is everything before it on the queue done. True: that wait made and done; false: the value's, as before (no part
/// known, no recordings' timeline, or not done in 1 s)
bool late_fix_part_wait() {
    if (!rec_timeline || !memory_late_part_on()) return false;
    const uint64_t seq = memory_late_fix_part();
    if (!seq) {
        st_lq_part_unknown.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    const auto t0 = std::chrono::steady_clock::now();
    bool done = false;
    for (int i = 0; i < 4 && !done; i++) {
        VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
        wi.semaphoreCount = 1, wi.pSemaphores = &rec_timeline, wi.pValues = &seq;
        const VkResult res = vkWaitSemaphores(dev.device, &wi, 250000000ull);
        done = res == VK_SUCCESS;
        // ((Triforce, 12-06) a lost device ends the game here, with its report: it used to go on to the value's wait, which took
        // the same answer four times and said "not done after 1 s", and the lost device was only met at the next submit, whose
        // report then named that submission's first commands, not this wait)
        const bool lost = res == VK_ERROR_DEVICE_LOST;
        if (lost) logf("vk: the GPU device was lost while the late pages' write-back part %llu was waited for (done %llu)",
                       (unsigned long long)seq, (unsigned long long)completed());
        if (res == VK_ERROR_DEVICE_LOST) device_lost();
    }
    st_lq_part.fetch_add(1, std::memory_order_relaxed);
    st_lq_part_ns.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(),
                            std::memory_order_relaxed);
    return done;
}
}
void vk_late_part_stats(int64_t* waits, int64_t* wait_ns, int64_t* unknown) {
    *waits = st_lq_part.exchange(0), *wait_ns = st_lq_part_ns.exchange(0), *unknown = st_lq_part_unknown.exchange(0);
}
void late_fix_flush_locked() {   // (dev.present_mu held)
    const uint64_t v = memory_late_fix_pending();
    if (!v) return;
    if (completed() < v && !late_fix_part_wait()) {   // ((Triforce, 11-29) RX_VK_LATE_PART: at the pages' part, above)
        const auto t0 = std::chrono::steady_clock::now();
        if (!vk_timeline_wait_sent(v)) {
            static std::atomic<int> logged{0};
            if (logged++ < 8) logf("vk: RX_VK_LATE_QUEUE: write-back %llu not done after 1 s (done %llu): the late pages copied as they are",
                                   (unsigned long long)v, (unsigned long long)completed());
            st_lq_timeouts.fetch_add(1, std::memory_order_relaxed);
        }
        st_lq_waits.fetch_add(1, std::memory_order_relaxed);
        st_lq_wait_ns.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(),
                                std::memory_order_relaxed);
    }
    memory_late_fix_apply(UINT64_MAX);   // (all pending: v is the highest of them)
}
void vk_late_queue_stats(int64_t* waits, int64_t* wait_ns, int64_t* timeouts) {
    *waits = st_lq_waits.exchange(0), *wait_ns = st_lq_wait_ns.exchange(0), *timeouts = st_lq_timeouts.exchange(0);
}
void queue_flush_locked() {   // (dev.present_mu held)
    late_fix_flush_locked();
    if (pend.cbs.empty()) return;
    VkSemaphoreSubmitInfo sig[3]{{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO}, {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO},
                                 {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO}};
    uint32_t n = 0;
    if (pend.any_signal) {
        sig[n].semaphore = timeline, sig[n].value = pend.signal, sig[n].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        n++;
    }
    if (pend.rec) {   // (the recordings' timeline too: wait_recorded waits on it, and held submits carried no signal of it)
        sig[n].semaphore = rec_timeline, sig[n].value = pend.rec, sig[n].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        n++;
    }
    sig[n].semaphore = batch_tl, sig[n].value = batch_next, sig[n].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    n++;
    VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    si.commandBufferInfoCount = (uint32_t)pend.cbs.size();
    si.pCommandBufferInfos = pend.cbs.data();
    si.signalSemaphoreInfoCount = n;
    si.pSignalSemaphoreInfos = sig;
    VkSemaphoreSubmitInfo bind_wait;   // (Triforce: after the memory of the mirrors' new pieces is bound, vk_memory.cpp)
    if (memory_mirror_bind_wait(&bind_wait)) si.waitSemaphoreInfoCount = 1, si.pWaitSemaphoreInfos = &bind_wait;
    PROF(PROF_QSUBMIT);
    VkResult res = vkQueueSubmit2(dev.queue, 1, &si, VK_NULL_HANDLE);
    if (res != VK_SUCCESS) res = submit_again(res, si, VK_NULL_HANDLE);   // (refused for want of memory: made again, submit_retry.h)
    static int failures;
    if (res != VK_SUCCESS && failures++ < 8) logf("vk: batched submit %llu failed (%d)", (unsigned long long)batch_next, (int)res);
    if (res == VK_ERROR_DEVICE_LOST) device_lost();
    if (res == VK_SUCCESS && pend.any_signal) note_queue_top(pend.signal);   // (Triforce: the stall line's)
    batch_flushed = batch_next;
    st_flushes++, st_batched_cbs += (int64_t)pend.cbs.size();
    st_reason[flush_reason]++;
    flush_reason = FR_OTHER;
    pend.cbs.clear(), pend.any_signal = false, pend.signal = 0, pend.rec = 0, pend.recs = 0;
    pend_held.store(false, std::memory_order_release);   // ((Triforce) RX_VK_PEND_HELD: nothing held now)
}
void queue_flush() {
    std::lock_guard lk(dev.present_mu);
    queue_flush_locked();
}
void device_wait_idle_locked() {   // (dev.present_mu held)
    queue_flush_locked();
    std::lock_guard pq(dev.present_queue_mu);
    vkDeviceWaitIdle(dev.device);
}
namespace {
// ((Triforce) RX_VK_RECORDER_PARTS: the parts handed over submitted first, at most settle_ns, before the look at what is held: a
// part still in the ring when a waiter flushed was held after it, and the wait for it never came back with RX_VK_BATCH. Unmet (a
// part's submit behind a present holding the queue's lock), what is held is sent if the lock is free, and the part the waiter
// needs sends what is held once submitted (part_submit: take_flush_owed). Without the hand-off: as before)
void queue_flush_for(int why, uint64_t settle_ns = UINT64_MAX) {
    const bool met = rec::settle_parts(rec::B_QUEUE_LOCK, settle_ns);
    if (!pend_held.load(std::memory_order_acquire) && pend_held_on()) {   // ((Triforce) RX_VK_PEND_HELD: nothing held, no lock)
        st_flush_lockfree.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    rec::Settled settled;   // (the parts waited for above: the lock waits for none)
    std::unique_lock lk(dev.present_mu, std::defer_lock);
    if (met) lk.lock();
    else if (!lk.try_lock()) return;
    if (pend.cbs.empty()) return;
    flush_reason = why;
    queue_flush_locked();
}
// (RX_VK_BATCH_POLL_US=<us>: a progress poll sends held submits only once the oldest has waited that long; 0: always.
// Default 2000: the game polls many times a frame, and each poll that flushed was a whole command submission, the cost
// batching is there to avoid. RX 7800 XT, RADV, Kokiri: 525 -> 67 poll flushes per 120 presents, 38 -> 42.5 fps; issues
// 413, 528)
void queue_flush_poll() {
    rec::Settled settled;   // ((Triforce) RX_VK_RECORDER_PARTS: a poll sends what is held, and waits for no part the recorder has yet to hold)
    static const int64_t us = getenv("RX_VK_BATCH_POLL_US") ? atoll(getenv("RX_VK_BATCH_POLL_US")) : 2000;
    if (!pend_held.load(std::memory_order_acquire) && pend_held_on()) {   // ((Triforce) RX_VK_PEND_HELD: nothing held, no lock)
        st_flush_lockfree.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    std::lock_guard lk(dev.present_mu);
    if (pend.cbs.empty()) return;
    if (us > 0 && std::chrono::steady_clock::now() - pend_since < std::chrono::microseconds(us)) return;
    flush_reason = FR_POLL;
    queue_flush_locked();
}
} // namespace
// ((Triforce, 11-26) a thread's waits for the GPU (wait_value, vk_timeline_wait, wait_recorded), summed for the slow submit's and
// present's line ("GPU waits"), and each one of 100 ms or more logged with where it was and how far the GPU had come (40 lines):
// the owner's 877 ms submit with 1.3 ms of named work)
thread_local int64_t tl_gpu_wait_ns = 0, tl_gpu_waits = 0;
struct GpuWaitTimer {
    const char* where;
    uint64_t v;
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    GpuWaitTimer(const char* w, uint64_t value) : where(w), v(value) {}
    ~GpuWaitTimer() {
        const int64_t ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
        tl_gpu_wait_ns += ns, tl_gpu_waits++;
        static std::atomic<int> logged{0};
        if (ns >= 100000000 && logged.fetch_add(1) < 40)
            logf("vk: a long GPU wait: %.1f ms in %s for %llu (done now %llu)", ns / 1e6, where, (unsigned long long)v,
                 (unsigned long long)completed());
    }
};
template <class F> auto gpu_timed(const char* where, F f) {   // ((Triforce, 11-26) a present-side wait, timed as GpuWaitTimer's)
    GpuWaitTimer t(where, 0);
    return f();
}
namespace {
void wait_value(uint64_t v) {
    GpuWaitTimer gwt("wait_value", v);
    queue_flush_for(FR_VALUE);
    VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    wi.semaphoreCount = 1;
    wi.pSemaphores = &timeline;
    wi.pValues = &v;
    vkWaitSemaphores(dev.device, &wi, UINT64_MAX);
}
bool wait_recorded(uint64_t f, uint64_t timeout_ns, int* ok);
/// (Triforce, lab; upstream #2419, #2458, #2125) the readback chain's three fixes, each behind a switch while they are measured:
/// RX_VK_REC_LAST=1 a value's recording is its LAST part (a fence or readback wait covers the whole submission),
/// RX_VK_TL_REC=1 the capture's wait for a write-back waits on the recordings' timeline where its recording is known,
/// RX_VK_RB_SETTLE=1 a readback lets the stopped work whose waits are met go on before it looks its write-back up.
/// In-run A/B (lab_ab.h): the knobs reclast, tlrec, rbsettle turn each on for their phases
bool rb_fix(int which) {
    // ((Triforce, 11-26) RX_VK_REC_LAST off by default again, with RX_VK_LATE_GPU (vk_memory.cpp late_gpu_mode): see there.
    // ((Triforce, 12-03) ON by default again with it (=0: off): the pair is the default now, see late_gpu_mode)
    static const bool env[3] = {!(getenv("RX_VK_REC_LAST") && atoi(getenv("RX_VK_REC_LAST")) == 0),
                                getenv("RX_VK_TL_REC") && atoi(getenv("RX_VK_TL_REC")) != 0,
                                getenv("RX_VK_RB_SETTLE") && atoi(getenv("RX_VK_RB_SETTLE")) != 0};
    static const char* const knob[3] = {"reclast", "tlrec", "rbsettle"};
    return env[which] || lab_ab::on(knob[which]);
}
} // namespace
uint64_t vk_timeline_completed() { return timeline ? completed() : 0; }
// ((Triforce, 11-26, diagnostics) the recordings' timeline: submitted so far, and done on the GPU)
uint64_t vk_rec_seq_now() { return rec_seq; }
uint64_t vk_rec_done_now() {
    uint64_t v = 0;
    if (rec_timeline) vkGetSemaphoreCounterValue(dev.device, rec_timeline, &v);
    return v;
}
/// ((Triforce, wp20, wb_rec_wait.h) RX_VK_WB_WAIT_REC=1: a wait for a write-back ends once its writer's recording is done
/// ((Triforce, 11-22, the performance audit's SYNC-122, after Source B's) a mode: 2 is the check, which ends no wait earlier
/// and has a readback's fallback count what 1 would not have waited (readback_fallback_wait); any other text is off)
static int wb_wait_rec_mode() {
    static const int v = [] {
        namespace wr = ::mkwvk::wb_rec_wait;
        const char* e = getenv("RX_VK_WB_WAIT_REC");
        const int m = wr::mode(e);
        if (m == wr::kOn)
            logf("vk: RX_VK_WB_WAIT_REC=1: a wait for a write-back still on the GPU ends once the recording its submission was "
                 "finished in is done, not when the submissions' timeline reaches it");
        else if (m == wr::kCheck)
            logf("vk: RX_VK_WB_WAIT_REC=2: the check: no wait ends earlier; a readback whose write-back is not recorded yet waits "
                 "in 1 ms slices and counts its part after the writer's recording was done");
        else if (e && *e && strcmp(e, "0"))
            logf("vk: RX_VK_WB_WAIT_REC=%s is not 0, 1 or 2: off", e);
        return m;
    }();
    return v;
}
/// ((Triforce, 11-22, SYNC-122) RX_VK_TL_REC=2: the old lookup of RX_VK_TL_REC, value_rec's recording (a submission's first
/// part unless RX_VK_REC_LAST: before its burst's write-backs are recorded). Any other number that turns RX_VK_TL_REC on, and
/// the lab knob tlrec, end the wait at the recording the submission was finished in, as RX_VK_WB_WAIT_REC=1 does
static bool tl_rec_first_part_on() {
    static const bool v = ::mkwvk::wb_rec_wait::tl_rec_first_part(getenv("RX_VK_TL_REC"));
    return v;
}
static thread_local int64_t wb_held_last_ns = 0;   // ((Triforce, wp20) this thread's last wait's held part: vk_timeline_wait_held_last)
/// What the calling thread's last wait on the recordings' timeline came back with (wait_recorded): one that came back
/// VK_ERROR_DEVICE_LOST is said there, and not again by vk_timeline_wait as a capture's wait that timed out
static thread_local VkResult wait_rec_result = VK_SUCCESS;
/// A timeline wait that came back VK_ERROR_DEVICE_LOST, said as a lost device (8 times at most). A driver that marks the
/// device lost signals every timeline waited on, returns VK_ERROR_DEVICE_LOST from the wait and may leave the counter's
/// value unwritten, so completed() read 0 and the log showed a capture's wait that "timed out (done 0)" where the GPU was
/// gone. Only the line: the next submit or the GPU hang watch ends the game, as before
static void wait_lost(const char* what, uint64_t v) {
    static std::atomic<int> logged{0};
    if (logged++ >= 8) return;
    logf("vk: %s %llu came back VK_ERROR_DEVICE_LOST: the GPU device is lost", what, (unsigned long long)v);
}
static thread_local int wb_wait_who = ::mkwvk::wb_rec_wait::kTake;   // ((Triforce, 11-22, SYNC-122) the wait's caller: vk_timeline_wait_from)
int64_t vk_timeline_wait_held_last() { return wb_held_last_ns; }
void vk_timeline_wait(uint64_t v) {   // (at most 250 ms: a submission held back behind the caller's thread goes on without it)
    GpuWaitTimer gwt("vk_timeline_wait", v);
    wb_held_last_ns = 0;
    if (!timeline) return;
    const uint64_t done0 = completed();
    if (done0 >= v) return;
    const auto t0 = std::chrono::steady_clock::now();
    // (Triforce, the stall line: a value past the queue's top was not handed to the GPU yet (a submission the event ordering
    // holds back, or one not recorded yet): its wait is the replay's, not the GPU's work)
    const bool unsent = v > stall_ct.queue_top.load(std::memory_order_relaxed);
    // ((Triforce, 11-22, SYNC-122) only with RX_VK_TL_REC=2 now: value_rec's recording is a first part)
    if (rb_fix(1) && tl_rec_first_part_on()) {   // (upstream #2458: where the recording that carries the value is known, its own timeline)
        int ok = 0;
        if (vk_ft_on()) vk_ft("gpuwait> value %llu on the recordings timeline (done %llu)", (unsigned long long)v, (unsigned long long)done0);
        if (wait_recorded(v, 250000000ull, &ok)) {
            const int64_t ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
            if (vk_ft_on()) vk_ft("gpuwait< %.3f ms (recording%s)", ns / 1e6, ok ? "" : ", timed out");
            stall_ct.wb_wait_ns.fetch_add(ns, std::memory_order_relaxed);
            stall_ct.wb_waits.fetch_add(1, std::memory_order_relaxed);
            const bool lost = wait_rec_result == VK_ERROR_DEVICE_LOST;   // (said by wait_recorded)
            if (!ok && !lost) {
                static std::atomic<int> logged{0};
                if (logged++ < 8) logf("vk: a capture's wait for write-back %llu timed out on the recordings' timeline (done %llu)", (unsigned long long)v, (unsigned long long)completed());
            }
            return;
        }
    }
    if (vk_ft_on()) vk_ft("gpuwait> value %llu (done %llu%s)", (unsigned long long)v, (unsigned long long)done0, unsent ? ", not sent yet" : "");
    queue_flush_for(FR_VALUE);
    // ((Triforce, wp20; the handoff's §12.9) first the recording v was finished in, on the recordings' timeline: once it is done
    // so are v's write-backs, whatever older submission stopped at an event wait holds the timeline below v (finish_recording).
    // Never longer than the timeline's own wait, which cannot reach v before it; what the timeline's wait takes after it is the
    // timeline held (stall_ct.wb_held_ns). RX_VK_WB_WAIT_REC=1: the wait ends there. Not known (v still being recorded, stopped,
    // or no recordings' timeline): the timeline's wait alone, as before. wb_rec_wait.h)
    namespace wr = ::mkwvk::wb_rec_wait;
    uint64_t seq = 0;
    if (rec_timeline) {
        std::lock_guard mk(rec_map_mu);
        seq = fin_rec.of(v);
    }
    // ((Triforce) RX_VK_PEND_HELD: a held submit's recording is registered after the flush above can have looked: found now, it
    // may be held, so flush again (nothing held: no lock)
    if (seq && pend_held_on()) queue_flush_for(FR_VALUE);
    bool rec_done = false;
    int64_t rec_ns = 0;
    if (seq) {
        VkSemaphoreWaitInfo ri{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
        ri.semaphoreCount = 1;
        ri.pSemaphores = &rec_timeline;
        ri.pValues = &seq;
        const VkResult rec_res = vkWaitSemaphores(dev.device, &ri, wr::kBoundNs);
        rec_done = rec_res == VK_SUCCESS;
        const bool rec_lost = rec_res == VK_ERROR_DEVICE_LOST;
        if (rec_lost) wait_lost("a capture's wait for the recording of write-back", v);
        rec_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
    }
    // ((Triforce, 11-22, SYNC-122) RX_VK_TL_REC and its knob end the wait here too, at the recording that finished v)
    const bool ends_here = wr::ends_by_switch(wb_wait_rec_mode(), rb_fix(1), tl_rec_first_part_on());
    if (!wr::ends_at_recording(ends_here, seq != 0, rec_done)) {
        VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
        wi.semaphoreCount = 1;
        wi.pSemaphores = &timeline;
        wi.pValues = &v;
        const VkResult res = vkWaitSemaphores(dev.device, &wi, wr::budget_left(wr::kBoundNs, rec_ns));
        if (res == VK_TIMEOUT) {
            static std::atomic<int> logged{0};
            if (logged++ < 8) logf("vk: a capture's wait for write-back %llu timed out (done %llu)", (unsigned long long)v, (unsigned long long)completed());
        }
        const bool lost = res == VK_ERROR_DEVICE_LOST;
        if (lost) wait_lost("a capture's wait for write-back", v);
    }
    // (Triforce) for the stall line: how long, how far ahead of the GPU, and whether a present's blit lay between: a blit that
    // went to the queue when its top was b runs before every value over b, after its swapchain image is acquired
    const int64_t waited_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
    if (vk_ft_on()) vk_ft("gpuwait< %.3f ms", waited_ns / 1e6);
    stall_ct.wb_wait_ns.fetch_add(waited_ns, std::memory_order_relaxed);
    stall_ct.wb_waits.fetch_add(1, std::memory_order_relaxed);
    if (unsent) stall_ct.wb_unsent.fetch_add(1, std::memory_order_relaxed), stall_ct.wb_unsent_ns.fetch_add(waited_ns, std::memory_order_relaxed);
    if (const int64_t held = wr::held_ns(seq != 0, rec_done, rec_ns, waited_ns)) {   // ((Triforce, wp20) the timeline held)
        stall_ct.wb_held.fetch_add(1, std::memory_order_relaxed), stall_ct.wb_held_ns.fetch_add(held, std::memory_order_relaxed);
        stall_ct.wb_held_by_ns[wb_wait_who].fetch_add(held, std::memory_order_relaxed);   // ((Triforce, 11-22, SYNC-122) by caller)
        wb_held_last_ns = held;
    }
    const uint64_t ahead = v - done0;
    uint64_t was = stall_ct.wb_ahead_max.load(std::memory_order_relaxed);
    while (ahead > was && !stall_ct.wb_ahead_max.compare_exchange_weak(was, ahead, std::memory_order_relaxed)) {}
    for (const auto& b : stall_ct.blit_after) {
        const uint64_t at = b.load(std::memory_order_relaxed);
        if (at && at >= done0 && at < v) {
            stall_ct.wb_behind_present.fetch_add(1, std::memory_order_relaxed);
            break;
        }
    }
}
/// ((Triforce, 11-22, SYNC-122) vk_timeline_wait for a caller other than a capture's take (wb_rec_wait.h Caller: a read or a
/// binding of a page put off): the same wait, its held part counted under that caller
void vk_timeline_wait_from(uint64_t v, int who) {
    wb_wait_who = who >= 0 && who < ::mkwvk::wb_rec_wait::kCallers ? who : ::mkwvk::wb_rec_wait::kTake;
    vk_timeline_wait(v);
    wb_wait_who = ::mkwvk::wb_rec_wait::kTake;
}
namespace {

int64_t st_wait_ns;   // (time the replay waited for a recording slot: the GPU behind)

// GPU time: a timestamp at the start and the end of each recording's command buffer, read when its slot comes
// round again (the work done by then)
VkQueryPool ts_pool = VK_NULL_HANDLE;
bool ts_pending[kRecordings];
int64_t st_gpu_ns, st_gpu_max_ns;
// (Triforce) and the same around the recording's upload command buffer, which goes to the queue before it when it holds any
// uploads: the textures' staging copies, the GPU's unswizzles and ASTC decodes, the mirrors' syncs. The GPU time above leaves
// it out: after an area change's 360 MB of uploads (the owner's test5 log) the 120-present line said 0.5 ms a frame of GPU
// time while a capture waited 61.6 ms for a write-back four submissions ahead
VkQueryPool ts_up_pool = VK_NULL_HANDLE;
bool ts_up_pending[kRecordings];
int64_t st_gpu_up_ns, st_gpu_up_max_ns;
// ((Triforce, 12-03) two pairs a slot, used in turn with the ring below (ts_up_pair flips at each use; without the ring the first
// pair alone): a use's upload command buffer resets and writes its pair, and the recording's command buffer of the slot's next use
// copies the other one, the use before's, into the ring. The next use's upload command buffer runs before that copy on the queue,
// but resets the other pair)
uint8_t ts_up_pair[kRecordings];
uint32_t ts_up_query(int slot) { return 4u * (uint32_t)slot + 2u * ts_up_pair[slot]; }
// ---- (Triforce, 11-23) RX_VK_QUERY_RING: a recording's timestamps read from memory the GPU copied them into, not with
// vkGetQueryPoolResults. On AMD's Windows driver that call cost about 0.6 ms a frame on the thread that replays the frame (two a
// recording, ~25 recordings a frame: 7.7% of its running time in a profile of an RX 6700 XT), and with RX_VK_RECORDER=thread each
// call is a boundary that waits for the recorder thread first. A slot's next use begins with a copy of its last use's timestamps
// (long done: the slot's fence was waited for) into the ring, each value with its availability word, before the queries are
// reset (query commands on one queue run in submission order), behind a transfer-to-host barrier; the next time the slot comes
// round, its fence waited for again, the CPU reads them. So each recording's GPU time arrives one turn of the ring later (48
// recordings, about two frames) and nothing waits for it: the dynamic resolution's clock and the overlay average over 30
// presents anyway. ((Triforce, 12-03) The upload command buffer's two (ts_up_pool) as well: they were read with
// vkGetQueryPoolResults still, a call for each recording that had uploads (on AMD's driver, where the mirrors' syncs are copies
// in that command buffer, most of them), since that command buffer resets them before the next use's copy could run. Now each slot
// has two pairs used in turn (ts_up_pair), and the copy takes the use before's.) Not without host-coherent memory for the ring (no
// invalidate, a boundary too). RX_VK_QUERY_RING=0: read with vkGetQueryPoolResults, as before. tests/test_query_ring.py
// (per slot: up to 3 of the recording's timestamps from word 0, the upload command buffer's 2 from word kRingUpWord, each a value
// and its availability word; 96 bytes a slot)
constexpr int kRingWords = 12, kRingUpWord = 8;
VkBuffer ts_ring = VK_NULL_HANDLE;
VmaAllocation ts_ring_alloc = nullptr;
const volatile uint64_t* ts_ring_map = nullptr;
bool ts_ring_copied[kRecordings];   // (the slot's last use copied its use before's timestamps: read them when it comes round)
bool ts_ring_up_copied[kRecordings];   // ((Triforce, 12-03) and its use before's upload command buffer's)
int64_t st_ring_read, st_ring_unavailable, st_ring_up_read;
bool query_ring_on() {
    static const bool v = !(getenv("RX_VK_QUERY_RING") && atoi(getenv("RX_VK_QUERY_RING")) == 0);
    return v;
}
/// (with ts_pool, the first time: where gpu_time_begin makes the pools) the ring, mapped and host-coherent, or none
void query_ring_make() {
    if (!query_ring_on() || ts_ring) return;
    void* mapped = nullptr;
    if (!create_buffer_cached(kRecordings * kRingWords * 8, VK_BUFFER_USAGE_TRANSFER_DST_BIT, ts_ring, ts_ring_alloc, &mapped, true) ||
        !mapped) {
        ts_ring = VK_NULL_HANDLE, ts_ring_alloc = nullptr;
        logf("vk: the timestamps' ring could not be made: read with vkGetQueryPoolResults (RX_VK_QUERY_RING)");
        return;
    }
    VkMemoryPropertyFlags flags = 0;
    alloc_memory_type(ts_ring_alloc, &flags);
    if (!(flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {   // (an invalidate would be a recorder boundary: the old way instead)
        destroy_buffer(ts_ring, ts_ring_alloc);
        ts_ring = VK_NULL_HANDLE, ts_ring_alloc = nullptr;
        logf("vk: no host-coherent memory for the timestamps' ring: read with vkGetQueryPoolResults (RX_VK_QUERY_RING)");
        return;
    }
    std::memset(mapped, 0, kRecordings * kRingWords * 8);
    ts_ring_map = (const volatile uint64_t*)mapped;
    logf("vk: the recordings' timestamps go through a ring the GPU copies them into, read a turn later without a driver call "
         "(RX_VK_QUERY_RING=0: vkGetQueryPoolResults)");
}
// ((Triforce, 11-23) gpu_busy.h: the same intervals as one union, for the dynamic resolution's clock; gpu_busy_mu: read back on more
// than one thread)
std::mutex gpu_busy_mu;
::mkwvk::gpu_busy::Union gpu_busy_union;
void gpu_busy_add(uint64_t begin, uint64_t finish) {
    std::lock_guard lk(gpu_busy_mu);
    gpu_busy_union.add(begin, finish);
}
int64_t gpu_busy_ns() {
    std::lock_guard lk(gpu_busy_mu);
    return (int64_t)((double)gpu_busy_union.ticks * (double)dev.props.limits.timestampPeriod);
}
// (Triforce, 11-15) the parallel replay's segments have their timestamps too (they had none: in the owner's test8 the GPU
// time line read 2.2 to 2.8 ms a frame while the helpers recorded, 6.4 without them), and their share is counted apart
int64_t st_gpu_seg_ns;

// ---- (Triforce, 11-22, the performance audit's OS-49, after Source B's) RX_VK_SIM_GPU_SLOW=<factor>, a lab switch: a slower
// GPU (sim_gpu.h). With it the timestamp pool has three a recording: its start, its work's end, its end; the replay's own
// recordings (not a parallel replay's segments) end with a burn between the last two, planned from the time owed, and the
// collection carries what it measured. A line every 10 s. Unset: two a recording, nothing else of it runs ----
struct SimGpu {
    bool tried = false, ready = false;
    VkPipeline pipe = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkBuffer sink = VK_NULL_HANDLE;
    VmaAllocation sink_alloc = nullptr;
    int64_t debt = 0, in_flight = 0;
    double ns_per_loop = sim_gpu::kFirstNsPerLoop;
    int64_t plan[kRecordings] = {};
    uint32_t loops[kRecordings] = {};
    double st_work = 0, st_added = 0, st_dropped = 0;   // (ns since the last line)
    int64_t st_burns = 0;
    std::chrono::steady_clock::time_point told{};
} slow;
std::mutex slow_mu;
double sim_gpu_factor() {
    static const double f = [] {
        const double v = sim_gpu::factor_of(getenv("RX_VK_SIM_GPU_SLOW"));
        if (v)
            logf("vk: a slower GPU simulated (RX_VK_SIM_GPU_SLOW=%.2f, a lab switch): %.2f ms of burn for each ms of the recordings' "
                 "work, inside their measured GPU time", v, v - 1.0);
        return v;
    }();
    return f;
}
int ts_count() {   // (timestamps a recording in ts_pool: 2, or 3 with the switch; the same for the run)
    static const int n = sim_gpu_factor() ? 3 : 2;
    return n;
}
/// (slow_mu held) the burn's pipeline, its sink and its descriptor set, made once
bool sim_ready() {
    if (slow.tried) return slow.ready;
    slow.tried = true;
    const VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, 8};
    VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo sli{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    sli.bindingCount = 1, sli.pBindings = &b;
    VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
    VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpi.maxSets = 1, dpi.poolSizeCount = 1, dpi.pPoolSizes = &ps;
    if (vkCreateDescriptorSetLayout(dev.device, &sli, nullptr, &slow.set_layout) == VK_SUCCESS &&
        vkCreateDescriptorPool(dev.device, &dpi, nullptr, &slow.pool) == VK_SUCCESS &&
        create_buffer(16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, slow.sink, slow.sink_alloc, nullptr)) {
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = slow.pool, ai.descriptorSetCount = 1, ai.pSetLayouts = &slow.set_layout;
        VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        li.setLayoutCount = 1, li.pSetLayouts = &slow.set_layout, li.pushConstantRangeCount = 1, li.pPushConstantRanges = &pr;
        VkShaderModule m = VK_NULL_HANDLE;
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        mi.codeSize = sizeof SIM_GPU_BURN_COMP_SPV, mi.pCode = SIM_GPU_BURN_COMP_SPV;
        if (vkAllocateDescriptorSets(dev.device, &ai, &slow.set) == VK_SUCCESS &&
            vkCreatePipelineLayout(dev.device, &li, nullptr, &slow.layout) == VK_SUCCESS &&
            vkCreateShaderModule(dev.device, &mi, nullptr, &m) == VK_SUCCESS) {
            VkDescriptorBufferInfo bi{slow.sink, 0, 16};
            VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = slow.set, w.dstBinding = 0, w.descriptorCount = 1, w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w.pBufferInfo = &bi;
            vkUpdateDescriptorSets(dev.device, 1, &w, 0, nullptr);
            VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
            ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
            ci.stage.module = m;
            ci.stage.pName = "main";
            ci.layout = slow.layout;
            if (bare_compute_pipeline(&ci, &slow.pipe) != VK_SUCCESS) slow.pipe = VK_NULL_HANDLE;   // (vk_draw.cpp: without the optimizer where the driver refuses it)
            vkDestroyShaderModule(dev.device, m, nullptr);
        }
    }
    slow.ready = slow.pipe != VK_NULL_HANDLE;
    if (!slow.ready) logf("vk: RX_VK_SIM_GPU_SLOW: the burn's pipeline was not made: no GPU time is added");
    return slow.ready;
}
/// (gpu_time_end, with the switch) the recording's work ends here: its middle timestamp, then, in the replay's own recordings,
/// the burn the time owed asks for, between full barriers
void sim_burn(Recording& r) {
    vkCmdWriteTimestamp2(r.cmd, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, ts_pool, 3 * r.slot + 1);
    std::lock_guard lk(slow_mu);
    slow.plan[r.slot] = 0, slow.loops[r.slot] = 0;
    if (r.segment || !sim_ready()) return;
    const int64_t ns = sim_gpu::plan_ns(slow.debt, slow.in_flight);
    if (!ns) return;
    const uint32_t loops = sim_gpu::loops_for(ns, slow.ns_per_loop);
    end_pass(r.cmd);
    full_barrier(r.cmd, "barrier (RX_VK_SIM_GPU_SLOW's burn)");
    vkCmdBindPipeline(r.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, slow.pipe);
    vkCmdBindDescriptorSets(r.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, slow.layout, 0, 1, &slow.set, 0, nullptr);
    const struct { uint32_t loops; float seed; } pc{loops, 1.0f + (float)r.slot};
    vkCmdPushConstants(r.cmd, slow.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    vkCmdDispatch(r.cmd, 1, 1, 1);
    full_barrier(r.cmd, "barrier (RX_VK_SIM_GPU_SLOW's burn)");
    slow.plan[r.slot] = ns, slow.loops[r.slot] = loops, slow.in_flight += ns, slow.st_burns++;
}
/// (gpu_time_collect, with the switch) a recording's three timestamps (null: not read): its work and its burn into the debt
void sim_collect(const Recording& r, const uint64_t* t) {
    std::lock_guard lk(slow_mu);
    const int64_t plan = slow.plan[r.slot];
    slow.in_flight -= plan, slow.plan[r.slot] = 0;
    if (!t || t[1] < t[0] || t[2] < t[1]) return;
    const double period = dev.props.limits.timestampPeriod;
    const int64_t work = (int64_t)((t[1] - t[0]) * period), added = (int64_t)((t[2] - t[1]) * period);
    const double o = sim_gpu::owed(slow.debt, work, added, sim_gpu_factor());
    slow.debt = sim_gpu::held(o);
    if (plan) slow.ns_per_loop = sim_gpu::calibrated(slow.ns_per_loop, added, slow.loops[r.slot]);
    slow.st_work += (double)work, slow.st_added += (double)added, slow.st_dropped += o - (double)slow.debt;
    const auto now = std::chrono::steady_clock::now();
    if (slow.told.time_since_epoch().count() == 0) slow.told = now;
    if (now - slow.told >= std::chrono::seconds(10)) {
        logf("vk: RX_VK_SIM_GPU_SLOW (10 s): %.0f ms of work, %.0f ms added in %lld burns: x%.2f of the asked x%.2f; %.0f ms "
             "dropped at the debt's bounds, %.1f ms owed; a loop %.2f ns", slow.st_work / 1e6, slow.st_added / 1e6,
             (long long)slow.st_burns, slow.st_work > 0 ? (slow.st_work + slow.st_added) / slow.st_work : 0.0, sim_gpu_factor(),
             slow.st_dropped / 1e6, slow.debt / 1e6, slow.ns_per_loop);
        slow.st_work = slow.st_added = slow.st_dropped = 0, slow.st_burns = 0, slow.told = now;
    }
}

/// ran: the slot's last use was submitted (recording_wait's answer: r.submitted is cleared by then)
void gpu_time_collect(Recording& r, bool ran) {
    if (ts_up_pool) {
        uint64_t t[2] = {0, 0};
        bool got = false;
        if (ts_ring_map) {   // ((Triforce, 12-03) the pair the slot's last use copied (its use before's), from memory)
            if (ts_ring_up_copied[r.slot] && ran) {
                const volatile uint64_t* w = ts_ring_map + (size_t)r.slot * kRingWords + kRingUpWord;
                t[0] = w[0], t[1] = w[2];
                got = w[1] != 0 && w[3] != 0;   // (each value's availability word)
                st_ring_up_read++;
            }
            ts_ring_up_copied[r.slot] = false;
            if (!ran) ts_up_pending[r.slot] = false;   // (the last use's upload command buffer never went out: nothing to copy)
        } else if (ts_up_pending[r.slot]) {
            ts_up_pending[r.slot] = false;
            got = vkGetQueryPoolResults(dev.device, ts_up_pool, ts_up_query(r.slot), 2, sizeof t, t, 8, VK_QUERY_RESULT_64_BIT) ==
                  VK_SUCCESS;
        }
        if (got && t[1] > t[0]) {
            const int64_t ns = (int64_t)((t[1] - t[0]) * (double)dev.props.limits.timestampPeriod);
            gpu_busy_add(t[0], t[1]);   // (Triforce, 11-23)
            st_gpu_up_ns += ns;
            st_gpu_up_max_ns = std::max(st_gpu_up_max_ns, ns);
            if (r.segment) st_gpu_seg_ns += ns;
        }
    }
    // ((Triforce, 11-23) RX_VK_QUERY_RING: the timestamps the slot's last use copied (those of its use before), from memory)
    const int tn = ts_count();
    uint64_t t[3] = {0, 0, 0};
    bool got = false;
    if (ts_ring_map) {
        if (!ts_ring_copied[r.slot] || !ran) return;   // (nothing copied, or the copy never went to the GPU)
        ts_ring_copied[r.slot] = false;
        const volatile uint64_t* w = ts_ring_map + (size_t)r.slot * kRingWords;
        got = true;
        for (int i = 0; i < tn; i++) {
            t[i] = w[2 * i];
            got = got && w[2 * i + 1] != 0;   // (each value's availability word)
        }
        st_ring_read++;
        if (!got) st_ring_unavailable++;
    } else {
        if (!ts_pool || !ts_pending[r.slot]) return;
        ts_pending[r.slot] = false;
        // ((Triforce, 11-22, OS-49) ts_count: three with RX_VK_SIM_GPU_SLOW, the last the recording's end: sim_collect)
        got = vkGetQueryPoolResults(dev.device, ts_pool, tn * r.slot, tn, sizeof t, t, 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS;
    }
    if (tn == 3) sim_collect(r, got ? t : nullptr);
    if (!got) return;
    if (t[tn - 1] <= t[0]) return;
    const int64_t ns = (int64_t)((t[tn - 1] - t[0]) * (double)dev.props.limits.timestampPeriod);
    gpu_busy_add(t[0], t[tn - 1]);   // (Triforce, 11-23)
    st_gpu_ns += ns;
    st_gpu_max_ns = std::max(st_gpu_max_ns, ns);
    if (r.segment) st_gpu_seg_ns += ns;
}
void gpu_time_begin(Recording& r) {
    if (!ts_pool) {
        VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qi.queryCount = ts_count() * kRecordings;
        if (vkCreateQueryPool(dev.device, &qi, nullptr, &ts_pool) != VK_SUCCESS) ts_pool = VK_NULL_HANDLE;
        if (!ts_pool) return;
        qi.queryCount = 4 * kRecordings;   // ((Triforce, 12-03) two pairs a slot: ts_up_pair)
        if (vkCreateQueryPool(dev.device, &qi, nullptr, &ts_up_pool) != VK_SUCCESS) ts_up_pool = VK_NULL_HANDLE;
        query_ring_make();   // (Triforce, 11-23)
    }
    // ((Triforce, 11-23) RX_VK_QUERY_RING: the slot's last use's timestamps (done: its fence was waited for) into the ring, before the
    // reset below, the command buffer just begun (no pass open); read when the slot comes round again, gpu_time_collect.
    // ((12-03) its upload command buffer's pair too, before this use's turns to the other pair)
    if (ts_ring_map && (ts_pending[r.slot] || ts_up_pending[r.slot])) {
        if (ts_pending[r.slot]) {
            ts_pending[r.slot] = false;
            vkCmdCopyQueryPoolResults(r.cmd, ts_pool, ts_count() * r.slot, ts_count(), ts_ring, (VkDeviceSize)r.slot * kRingWords * 8,
                                      16, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
            ts_ring_copied[r.slot] = true;
        }
        if (ts_up_pending[r.slot]) {
            ts_up_pending[r.slot] = false;
            vkCmdCopyQueryPoolResults(r.cmd, ts_up_pool, ts_up_query(r.slot), 2, ts_ring,
                                      ((VkDeviceSize)r.slot * kRingWords + kRingUpWord) * 8, 16,
                                      VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
            ts_ring_up_copied[r.slot] = true;
        }
        VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        mb.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        mb.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT, mb.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
        VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        di.memoryBarrierCount = 1, di.pMemoryBarriers = &mb;
        vkCmdPipelineBarrier2(r.cmd, &di);
    }
    vkCmdResetQueryPool(r.cmd, ts_pool, ts_count() * r.slot, ts_count());
    vkCmdWriteTimestamp2(r.cmd, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, ts_pool, ts_count() * r.slot);
    if (ts_up_pool) {   // (in the upload command buffer, begun just before)
        if (ts_ring_map) ts_up_pair[r.slot] ^= 1;   // ((Triforce, 12-03) this use's pair: the other one from the one copied above)
        vkCmdResetQueryPool(r.upload, ts_up_pool, ts_up_query(r.slot), 2);
        vkCmdWriteTimestamp2(r.upload, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, ts_up_pool, ts_up_query(r.slot));
    }
}
/// uploads: the upload command buffer goes to the queue (submit_recording); one that does not is never read
void gpu_time_end(Recording& r, bool uploads) {
    if (!ts_pool) return;
    if (ts_count() == 3) sim_burn(r);   // ((Triforce, 11-22, OS-49) RX_VK_SIM_GPU_SLOW: its work's end, then the burn)
    vkCmdWriteTimestamp2(r.cmd, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, ts_pool, ts_count() * r.slot + ts_count() - 1);
    ts_pending[r.slot] = true;
    if (ts_up_pool) {
        vkCmdWriteTimestamp2(r.upload, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, ts_up_pool, ts_up_query(r.slot) + 1);
        ts_up_pending[r.slot] = uploads;
    }
}


// ---- (Triforce, 11-17) samples-passed reports from occlusion queries: RX_VK_OCC_QUERY (default on, =0 off; occ_answer.h) ----
// NVN_COUNTER_TYPE_SAMPLES_PASSED reports (the game's render job f_80084de0, near lr 0x800876dc: ~1,700 a frame at Castle
// Town in the lab, into a ring of report records: ~49,000 addresses in 600 presents) tell the game which objects show; it
// does not draw one whose count is 0. The replay writes each report as it passes it (NOP_REPORT_COUNTER), with 4096 for the
// count (everything visible: RX_VK_OCC_FIXED). The lab's upper bound, every count 0 (everything hidden, which breaks the
// picture and turns the sun white): 2955 -> 1826 draws at Castle Town, 1522 -> 1093 at the Market, +17-18% fps.
// With this the replay still writes that placeholder, where and as it did, and the draws from a reset to its report are
// counted by Vulkan occlusion queries (precise where the device has occlusionQueryPrecise); once the recording that holds
// them is done on the GPU the count goes into the report's record, over the placeholder, as NX2navi writes a report at
// completion (runtime/vk_exec_xfer.c). The game reads its counts once it has waited for the frame. (11-17, the lab: an
// earlier frame's count kept per address could not answer a report as it is written: the addresses rotate, the last count
// for one was another object's or too old, and most reports are written by the dry pass, far ahead of the GPU.)
//   - each recording slot has its block of kOccPerSlot queries, and each begin of a slot a new serial (occ_slot_begin): a
//     count is matched to its recording by that serial, never by the command buffer's handle, which the slot reuses every
//     kRecordings recordings. The block is reset on the host after it is read (hostQueryReset: only the queries the
//     recording took), else by the recording's command buffer as it begins. A query is begun by the first draw of a pass
//     while counting (vk_draw.cpp, occ_draw_begin) and ended with the pass (end_pass) or at the report. A count's queries
//     follow one another in their block (occ::Counter);
//   - the counting: the replay's, one per NVN queue's state (occ_mains, under replay_mu, whichever thread holds it: with
//     RX_VK_ASYNC=0 the game's submitting threads take turns), and a parallel replay's segment's, the thread's own
//     (occ_seg). A parallel replay gives the replay's counting up (occ_serial_give_up): a report after it without a reset
//     of its own is not measured;
//   - a report counted whole goes with its recording's slot (OccSlot::reps), by its address and its place in the stream
//     (occ_pos: the same for the dry pass that writes its placeholder and the thread that records its draws). When the
//     recording is submitted its slot is sealed with its number on the recordings' timeline (occ_seal): submit_recording
//     for the replay's recordings, and replay_handle's own submit for a parallel replay's segments, which signal the
//     recordings' timeline too while the queries run (11-17, the lab: the segments' recordings were never sealed, and
//     their counts, 83% of all, were dropped as "never sent" when their slots came round). The sealed slots the GPU is done
//     with are read (one look at that timeline, no wait, occ_harvest_done) where the GPU's progress is learnt anyway: as a
//     game's fence wait ends (wait_counted: the game reads its counts after it), at each recording's begin and at each
//     present; at the latest when the slot comes round again (recording_wait has waited for it);
//   - the count is written (occ_write) only when it is whole (every query available, no draw left out, reset and report
//     in one recording), read back at most occ::kLateAge presents after its report, its report is still the newest at its
//     address (occ::Writers: the ring has not come round to another object's report there, no small buffer clear or other
//     counter type rewrote the record in the stream since), and the word still holds what the replay left there: a
//     compare-and-write under occ_mu, so a count never lands over the game's CPU re-arming the record (NX2navi's
//     vk_exec_xfer.c Pending: "Ocarina re-arms its condition records with 1 for the next frame"). Else the record keeps
//     its 4096 (or what the CPU wrote). A count of 0 is written as 0: the object is hidden;
//   - a render condition (NOP_RENDER_COND) reads report words as the replay passes it (the replay thread or the dry pass,
//     in stream order with the placements), decided as NX2navi decides it (vk_exec_xfer.c counter_word, cond_enabled): a
//     word whose newest report is a samples-passed one whose count is still to come is unknown, and the condition renders;
//     a word whose count was written, or for which none comes, is read from memory as before, where a written 0 can skip
//     the draws and clears it gates (occ_cond, occ::cond_decide). RX_VK_OCC_COND=0: a condition on a samples-passed word
//     always renders (the counts are still written). In the lab knob's off phases the answer is the one from memory, as
//     before. RX_VK_OCC_LOG_COND=1: one such condition in 499 logged (300 lines), with both words and their sources.
//     (11-22) A draw that a written count's condition turned off, between a reset and its report, gates that count
//     (occ_gate_note, occ::Counter::gate): its 0 is the skip's, not the object's. The game's CPU reads a count after its
//     frame wait and draws a hidden object's proxy instead of the object; most counts land after the CPU has read the
//     4096 (the line: written after the next present, recordings read at a recording's begin, not at a game's wait), so the
//     game keeps drawing the object under the condition, the condition reads the skip's 0 and the object stays hidden
//     (tickets: items and trees in the Forest Temple, black interiors; RX_VK_OCC_QUERY=0 showed them). The line counts the
//     gated counts and the conditions that read one; RX_VK_OCC_GATE=1: such a condition renders (cond_decide), the
//     count is still written for the CPU. Off by default.
//     ((Triforce, 11-24) RX_VK_OCC_GATED_VISIBLE, on by default: a gated count of 0 is not written (occ::complete): its
//     record keeps 4096. The queries counted nothing for the draw the condition left out, so that 0 is not known to be the
//     object's, and the game's CPU, reading it, stopped drawing an object that may be in view until its proxy's count
//     brought it back: an object coming and going. Not known is visible. =0: written as 0, as before.)
// The writes, the coherence: a count is written as the replay writes a report (the guest page marked written, the
// write-back diff's shadows told, memory_cpu_owned: the word is cut out of the mirrors' write-backs, so a mirror's stale
// copy never lands over it; with the lazy write-back such a page is never owed, and a CPU write to an owed page pays first),
// and under occ_mu, as is each placeholder's write with its Writers entry and a small clear's: a count cannot land after a
// later report's placeholder or a clear. occ_mu is never taken with dev.present_mu held (a lazy payment takes it).
// RX_VK_OCC_QUERY_SKIP=<addr>[,...]: these report addresses keep the fixed answer. The line every 600 presents is followed
// (at its 1st and every 10th) by the first 64 report addresses with their counts.
// Lab: RX_VK_LAB_AB naming the knob occq runs the queries the whole run; a report placed in a phase without the knob gets
// no count written (4096 stays, as before).
constexpr uint32_t kOccPerSlot = 1024;   // (a recording is ~120-512 draws, a segment ~160 or more; a count is a query a pass)
struct OccSlot {
    uint32_t used = 0;       // (queries of the block taken by the recording made in it, not yet reset)
    bool armed = false;      // (its block is reset: queries may begin)
    uint64_t serial = 0;     // (the recording being made in it: a new one at each begin, occ_serial_next)
    std::vector<occ::Rep> reps;   // (reports counted whole in it: its recording thread's until it is sealed)
    bool sealed = false;     // (submitted: used and reps are the readers' (occ_mu) until it is read or begun again)
    uint64_t seq = 0;        // (its number on the recordings' timeline; 0: none, its fence or batch tells)
    bool copied = false;     // ((Triforce) RX_VK_OCC_COPY: its block copied into occ_host at its recording's end (occ_copy_slot)
};
OccSlot occ_slots[kRecordings];
// ---- ((Triforce, 11-24, after Source A's) RX_VK_OCC_COPY: a slot's counts copied by the GPU at its recording's end ----
// vkCmdCopyQueryPoolResults after the recording's last pass, before its host barrier, into a buffer in host memory, which
// occ_read_slot reads as plain memory once the GPU is done with the recording. Read from the pool (vkGetQueryPoolResults),
// each query cost ~3.4 us in the driver on an Arc B580 (driver 101.9154; the time grew with the queries read, not with the
// calls): Source A measured 7.4 ms of the render thread's 28.8 ms a frame in Castle Town's market there, 34.8 fps against
// 45.8 with the copy. The copies cost GPU time (~2 ms a frame there for ~1,400 queries), so they are on by default only where
// that was measured: Intel's Windows driver on a discrete GPU (Arc). A slot whose copy left any query not available (one
// never ended, or the copy ran first) is read from the pool as before. RX_VK_OCC_COPY=1: on with any driver; =0: off
VkBuffer occ_host_buf = VK_NULL_HANDLE;
VmaAllocation occ_host_alloc = nullptr;
volatile uint64_t* occ_host = nullptr;   // ((count, availability) for each query of the pool, at its place in the pool)
int64_t occ_copy_slots = 0, occ_copy_fell_back = 0;   // (occ_mu: slots read from their copy, and from the pool after one)
bool occ_copy_wanted() {
    if (const char* e = getenv("RX_VK_OCC_COPY")) return atoi(e) != 0;
    return dev.driver_id == VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS && dev.props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
}
std::atomic<uint64_t> occ_serial_next{0};
std::atomic<int> occ_pending{0};         // (sealed slots with reports not read yet; always 0 with the switch off)
std::atomic<int64_t> occ_presents{0};    // (presents_now, for every thread: the latencies, the prune)
VkQueryPool occ_pool = VK_NULL_HANDLE;
VkQueryControlFlags occ_flags = 0;
bool occ_host_reset = false;   // (hostQueryReset: a block's used queries reset on the host once read, not all in each recording)
bool occ_env_real = false;     // (RX_VK_OCC_QUERY=1: the counts written; else only for reports in the lab knob's phases)
bool occ_cond_on = true;       // (RX_VK_OCC_COND=0: a render condition on a samples-passed word always renders)
bool occ_log_cond = false;     // (RX_VK_OCC_LOG_COND=1: one such condition in 499 logged, 300 lines at most)
bool occ_gate_on = true;       // (on by default, RX_VK_OCC_GATE=0: off: a condition on a count over a draw a written count skipped renders)
bool occ_gated_visible = true;   // ((Triforce, 11-24) on by default, RX_VK_OCC_GATED_VISIBLE=0: off: such a count of 0 is not written, the record keeps 4096)
std::vector<uint64_t> occ_skip;
std::mutex occ_mu;   // (the sealed slots, the writers, the stats, the sites; a placeholder's write with its entry; the counts' writes)
// (the replay thread's, in stream order (the serial replay or the dry pass): the queue state whose render condition a
// written count turned off, until its next condition or render enable; the draws and clears it skips, for the line)
const NvnState* occ_cond_off = nullptr;
// ((11-22) a parallel replay's segment thread: the queue state the dry pass's condition turned off from a written count, as
// par_conds tells it (2); until its next condition or render enable. The counting it gates: occ_gate_note)
thread_local const NvnState* occ_seg_off = nullptr;
std::atomic<int64_t> occ_skips_draw{0}, occ_skips_clear{0};
occ::Writers occ_writers;
occ::Stats occ_st;
occ::Sites occ_sites;
occ::Distinct occ_distinct;
std::atomic<bool> occ_keep{false};   // (the game reported twice without a reset: counting goes on past reports, as NVN counts)
occ::Counter& occ_ctr();   // (the counting the thread records for: the replay's, its queue's, or the segment's; below rmode)
thread_local bool occ_open_here = false;   // (this thread began the query open now: end_pass on another thread leaves it alone)
/// RX_VK_OCC_QUERY=1, or the lab knob occq: the pool and the switches, once (begin_recording); false: off, nothing changes
bool occ_init() {
    // (11-17: on by default after the night's measures, +2.7..+4.6% in every scene, no flicker; RX_VK_OCC_QUERY=0: off.
    // With the lab knob occq and no switch set, the knob's phases decide as before)
    const char* e = getenv("RX_VK_OCC_QUERY");
    lab_ab::init();
    bool knob = false;
    for (int k = 0; k < lab_ab::n_knobs; k++) knob = knob || occ::knob_names(lab_ab::knobs[k].name, "occq");
    // ((Triforce, 12-04) OFF by default while the late pages' second copy is the GPU's (RX_VK_LATE_GPU, vk_memory.cpp
    // late_gpu_mode, on by default since v0.9.2): with it the counts' render conditions skipped draws the game wanted, the
    // road outside the Market's gate at night blinking out frame by frame (#bug-tracker, 8 tickets on v0.9.2; the lab's
    // night road, cell blinks a 28 s log: 60 with both, 4 with the counts off, 0 with RX_VK_LATE_GPU=0 as v0.9.1; 10 with
    // RX_VK_OCC_COND=0 at 91 fps). Without the counts: the road 98.7 -> 103.5 fps; the eleven-area tour 106.8 -> 108.9 fps,
    // 1% low the same, stalls 26 -> 27, frames over 33 ms 46 -> 59. The counts' +3-5% of 11-17 came before the game ran a
    // frame ahead. RX_VK_OCC_QUERY=1: on; with RX_VK_LATE_GPU=0 they are on, as before)
    occ_env_real = e ? atoi(e) != 0 : !knob && late_gpu_mode_shared() == 0;
    if (!occ_env_real && !knob) {
        if (!e) logf("vk: occlusion queries off: the game's samples-passed reports keep 4096 (everything shown), as the late pages' "
                     "second copy is the GPU's (RX_VK_LATE_GPU); RX_VK_OCC_QUERY=1: on");
        return false;
    }
    VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    qi.queryType = VK_QUERY_TYPE_OCCLUSION;
    qi.queryCount = kOccPerSlot * kRecordings;
    if (vkCreateQueryPool(dev.device, &qi, nullptr, &occ_pool) != VK_SUCCESS) {
        occ_pool = VK_NULL_HANDLE;
        logf("vk: occlusion queries (RX_VK_OCC_QUERY): the query pool could not be made: samples-passed reports stay fixed");
        return false;
    }
    occ_flags = dev.features.occlusionQueryPrecise ? VK_QUERY_CONTROL_PRECISE_BIT : 0;
    if (occ_copy_wanted()) {   // ((Triforce) RX_VK_OCC_COPY: the copies' buffer, 16 bytes a query)
        void* m = nullptr;
        if (create_buffer_cached((uint64_t)qi.queryCount * 16, VK_BUFFER_USAGE_TRANSFER_DST_BIT, occ_host_buf, occ_host_alloc, &m) && m) {
            occ_host = (volatile uint64_t*)m;
        } else {
            if (occ_host_buf) destroy_buffer(occ_host_buf, occ_host_alloc);
            occ_host_buf = VK_NULL_HANDLE, occ_host_alloc = nullptr;
        }
        logf("vk: occlusion queries: their counts %s (RX_VK_OCC_COPY%s)",
             occ_host ? "copied into host memory at each recording's end, read from there" : "read from the pool: the copies' buffer could not be made",
             getenv("RX_VK_OCC_COPY") ? "" : ": on by default with Intel's Windows driver on an Arc card; =0: off");
    }
    occ_host_reset = dev.vk12.hostQueryReset != VK_FALSE;
    if (occ_host_reset) vkResetQueryPool(dev.device, occ_pool, 0, qi.queryCount);   // (all of them, once: then as they are read)
    occ_skip = occ::parse_addrs(getenv("RX_VK_OCC_QUERY_SKIP"));
    occ_cond_on = !getenv("RX_VK_OCC_COND") || atoi(getenv("RX_VK_OCC_COND")) != 0;
    occ_log_cond = getenv("RX_VK_OCC_LOG_COND") && atoi(getenv("RX_VK_OCC_LOG_COND")) != 0;
    // ((Triforce, 11-22) on by default: the lab A/B at the Market, 3+3, 77.6 against 77.1 fps with it (1% low 49.5 against 47.8),
    // and a player's invisible trees and drops (Forest Temple) came back with the queries off. RX_VK_OCC_GATE=0: off)
    occ_gate_on = !(getenv("RX_VK_OCC_GATE") && atoi(getenv("RX_VK_OCC_GATE")) == 0);
    // ((Triforce, 11-24) a count of 0 over a draw a written count's condition left out is not known to be the object's: it is
    // not written, the record keeps 4096 (occ::complete). RX_VK_OCC_GATED_VISIBLE=0: written as 0, as before)
    occ_gated_visible = !(getenv("RX_VK_OCC_GATED_VISIBLE") && atoi(getenv("RX_VK_OCC_GATED_VISIBLE")) == 0);
    logf("vk: occlusion queries: a count of 0 over a draw that a written count's condition left out is %s "
         "(RX_VK_OCC_GATED_VISIBLE=%s)", occ_gated_visible ? "not written: its record keeps 4096, visible" : "written as 0, as before",
         occ_gated_visible ? "0: written as 0, as before" : "1: not written");
    logf("vk: occlusion queries (RX_VK_OCC_QUERY%s): samples-passed reports written 4096 at the replay as before, and their "
         "counts written into the records once the GPU is done%s; %s counts, %d recordings x %u queries, reset %s; done "
         "recordings found on %s; %zu report addresses kept fixed (RX_VK_OCC_QUERY_SKIP); render conditions on their words: %s%s%s",
         occ_env_real ? "=1" : ", lab knob occq", occ_env_real ? "" : " (for reports in the knob's phases)",
         occ_flags ? "precise" : "non-precise (no occlusionQueryPrecise)", kRecordings, kOccPerSlot,
         occ_host_reset ? "on the host once read" : "in each recording (no hostQueryReset)",
         rec_timeline ? "the recordings' timeline" : "their fences (no recordings' timeline: the replay thread only)", occ_skip.size(),
         occ_cond_on ? "a count still to come renders, a written one is read from memory (a 0 skips)"
                     : "always rendered (RX_VK_OCC_COND=0)",
         occ_gate_on ? "; RX_VK_OCC_GATE=1: one on a count over a draw a written count skipped renders" : "",
         occ_log_cond ? "; RX_VK_OCC_LOG_COND=1: one in 499 logged" : "");
    return true;
}
/// The recording slot whose command buffer this is, its block armed (-1: none)
int occ_slot_of(VkCommandBuffer cmd) {
    for (int i = 0; i < kRecordings; i++)
        if (recordings[i].cmd == cmd) return occ_slots[i].armed ? i : -1;
    return -1;
}
/// The serial of the recording being made in cmd (0: none)
uint64_t occ_serial_of(VkCommandBuffer cmd, int* slot) {
    *slot = occ_slot_of(cmd);
    return *slot >= 0 ? occ_slots[*slot].serial : 0;
}
/// (occ_mu held) A count into its report's record, the count word only (the timestamp beside it stays the replay's), and
/// only while the word still holds expect, what the replay left there: a compare-and-write on the guest word itself, so a
/// count read back late never lands over the game's CPU re-arming the record for its next frame (NX2navi vk_exec_xfer.c,
/// the Pending table's comment: the CPU re-arms its condition records with 1 between frames; a later CPU write simply
/// overwrites the count, in its order). Then as the replay writes a record (NOP_REPORT_COUNTER, guest_cpu_write): the
/// guest page marked written, the write-back diff's shadows told (guest_cpu_wrote), and the word kept out of the mirrors'
/// write-backs (memory_cpu_owned: no write-back of a mirror's stale copy lands over it). False: not written
bool occ_write(uint64_t addr, uint64_t expect, uint64_t count) {
    uint64_t avail = 0;
    uint8_t* const p = host->gpu_ptr ? host->gpu_ptr(addr, &avail) : nullptr;
    bool ok;
    if (p && avail >= 8 && !((uintptr_t)p & 7)) {
        ok = __atomic_compare_exchange_n(reinterpret_cast<uint64_t*>(p), &expect, count, false, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
        if (ok && host->mark_written) host->mark_written(p, 8);
    } else {   // (not one aligned word of the window: read, compare and write; no record of the game's is like that)
        uint64_t now = 0;
        ok = host->gpu_read(addr, &now, 8) && now == expect && host->gpu_write(addr, &count, 8);
    }
    if (!ok) return false;
    guest_cpu_wrote(addr, 8);
    memory_cpu_owned(host->gpu_guest(addr), 16);
    return true;
}
/// (occ_mu held) A sealed slot whose recording the GPU is done with: its block read (no WAIT bit) and the whole counts
/// written into their records (occ::complete); then the queries it took reset on the host (hostQueryReset). at: where
void occ_read_slot(int i, occ::Stats::At at) {
    OccSlot& sl = occ_slots[i];
    if (!sl.reps.empty()) {
        static std::vector<uint64_t> v;   // (occ_mu)
        v.assign(2 * (size_t)sl.used, 0);
        bool from_copy = false;   // ((Triforce) RX_VK_OCC_COPY: the slot's copy, whole: every query of it available there)
        if (sl.copied && occ_host && sl.used) {
            invalidate_mapped(occ_host_alloc, (uint64_t)kOccPerSlot * kRecordings * 16);
            const size_t at = 2 * (size_t)i * kOccPerSlot;
            from_copy = true;
            for (size_t q = 0; q < v.size(); q++) v[q] = occ_host[at + q];
            for (size_t q = 1; q < v.size() && from_copy; q += 2) from_copy = v[q] != 0;
            if (from_copy) occ_copy_slots++;
            else occ_copy_fell_back++, std::fill(v.begin(), v.end(), 0);
        }
        const VkResult res = from_copy ? VK_SUCCESS
                           : sl.used ? vkGetQueryPoolResults(dev.device, occ_pool, (uint32_t)i * kOccPerSlot, sl.used, v.size() * 8,
                                                             v.data(), 16, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT)
                                     : VK_SUCCESS;
        occ::complete(sl.reps, v.data(), sl.used, res == VK_SUCCESS || res == VK_NOT_READY, occ_writers,
                      occ_presents.load(std::memory_order_relaxed), occ_st,
                      [](uint64_t addr, uint64_t expect, uint64_t count) {
                          const bool ok = occ_write(addr, expect, count);
                          if (ok) occ_sites.wrote(addr);
                          return ok;
                      },
                      [](uint64_t addr, uint64_t count) { occ_sites.measured(addr, count); }, occ_gated_visible);
        occ_st.at[at]++;
        sl.reps.clear();
        if (sl.sealed) occ_pending.fetch_sub(1, std::memory_order_relaxed);
    }
    if (occ_host_reset && sl.used) vkResetQueryPool(dev.device, occ_pool, (uint32_t)i * kOccPerSlot, sl.used), sl.used = 0;
    sl.sealed = false, sl.copied = false;
}
/// The sealed recordings the GPU is done with, read and their counts written: one look at the recordings' timeline, nothing
/// waits. From any thread: a game's fence wait that ended (wait_counted), a recording's begin and a present (the replay
/// thread's, replay_mu). Without the recordings' timeline only the replay thread looks, at their fences and batches
void occ_harvest_done(occ::Stats::At at) {
    if (!occ_pending.load(std::memory_order_acquire)) return;
    if (!rec_timeline && at == occ::Stats::kAtWait) return;
    std::lock_guard lk(occ_mu);
    uint64_t done = 0, batch_done = 0;
    bool batch_read = false;
    if (rec_timeline) vkGetSemaphoreCounterValue(dev.device, rec_timeline, &done);
    for (int i = 0; i < kRecordings && occ_pending.load(std::memory_order_relaxed); i++) {
        OccSlot& sl = occ_slots[i];
        if (!sl.sealed || sl.reps.empty()) continue;
        bool is_done;
        if (sl.seq) {
            is_done = sl.seq <= done;
        } else {   // (no recordings' timeline: the replay thread, as recording_wait knows the slot)
            if (at == occ::Stats::kAtWait) continue;
            const Recording& o = recordings[i];
            if (!o.submitted) continue;
            if (o.batch) {
                if (!batch_read) vkGetSemaphoreCounterValue(dev.device, batch_tl, &batch_done), batch_read = true;
                is_done = batch_done >= o.batch;
            } else {
                is_done = vkWaitForFences(dev.device, 1, &o.fence, VK_TRUE, 0) == VK_SUCCESS;
            }
        }
        if (is_done) occ_read_slot(i, at);
    }
}
/// Before a recording slot is begun again (recording_wait has waited for its last recording): its block read if it was
/// sealed (submitted), else its reports dropped (it never went to the GPU); its queries reset either way. Then the other
/// sealed slots the GPU is done with. Here the recorder thread (RX_VK_RECORDER) is idle already: recording_wait and the
/// slot's pool reset wait for it
void occ_before_begin(Recording& r) {
    {
        std::lock_guard lk(occ_mu);
        OccSlot& sl = occ_slots[r.slot];
        if (sl.sealed) {
            occ_read_slot(r.slot, occ::Stats::kAtReuse);
        } else if (!sl.reps.empty()) {
            occ::dropped(sl.reps, occ_writers, occ_st);
            sl.reps.clear();
        }
        if (occ_host_reset && sl.used) vkResetQueryPool(dev.device, occ_pool, (uint32_t)r.slot * kOccPerSlot, sl.used), sl.used = 0;
        sl.armed = false, sl.sealed = false, sl.seq = 0, sl.copied = false;
    }
    occ_harvest_done(occ::Stats::kAtBegin);
}
/// A recording slot begun (its command buffer just begun): a new serial; the block reset in it (without hostQueryReset:
/// with it, it was reset on the host once read); queries may begin. Not sealed: nothing but its recording thread touches it
/// ((Triforce) RX_VK_OCC_COPY) The queries the recording took, copied into occ_host after its last pass (every query of it
/// ended there: a query is ended in the recording it was begun in), before its host barrier (host_read_barrier: the copy's
/// writes made visible to the host). Not sealed yet: nothing but its recording thread touches the slot
void occ_copy_slot(Recording& r) {
    if (!occ_host || !occ_live) return;
    OccSlot& sl = occ_slots[r.slot];
    if (!sl.armed || !sl.used) return;
    vkCmdCopyQueryPoolResults(r.cmd, occ_pool, (uint32_t)r.slot * kOccPerSlot, sl.used, occ_host_buf,
                              (VkDeviceSize)r.slot * kOccPerSlot * 16, 16, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    sl.copied = true;
}
void occ_slot_begin(Recording& r) {
    OccSlot& sl = occ_slots[r.slot];
    if (!occ_host_reset) vkCmdResetQueryPool(r.cmd, occ_pool, (uint32_t)r.slot * kOccPerSlot, kOccPerSlot), sl.used = 0;
    sl.serial = occ_serial_next.fetch_add(1, std::memory_order_relaxed) + 1;
    sl.armed = true;
}
/// A recording went to the queue (submit_recording, with dev.present_mu no longer held: a reader writes guest memory under
/// occ_mu, and a lazy write-back's payment takes dev.present_mu). seq: its number on the recordings' timeline (0: none).
/// From now on its block and reports are the readers', and read once that timeline reaches seq
void occ_seal(Recording& r, uint64_t seq) {
    std::lock_guard lk(occ_mu);
    OccSlot& sl = occ_slots[r.slot];
    if (!sl.armed || sl.sealed) return;
    sl.sealed = true, sl.seq = seq;
    if (!sl.reps.empty()) occ_pending.fetch_add(1, std::memory_order_release);
}
/// The open query of c ends (inside its pass: at the pass's end, a report or a reset). Only in the recording it was begun
/// in: elsewhere it cannot be ended, and the count is lost
void occ_close(occ::Counter& c, VkCommandBuffer cmd) {
    if (c.open < 0) return;
    int slot;
    if (c.slot >= 0 && occ_serial_of(cmd, &slot) == c.serial && slot == c.slot)
        vkCmdEndQuery(cmd, occ_pool, (uint32_t)c.slot * kOccPerSlot + (uint32_t)c.open);
    else
        c.lost = true, c.why = occ::Counter::kOtherCmd;
    c.open = -1;
    occ_open_here = false;
}
/// A parallel replay's segment begins or ends on this thread (record_segment): the segment's counting starts afresh (the
/// query of its pass ended first)
void occ_segment_edge(VkCommandBuffer cmd) {
    occ::Counter& c = occ_ctr();
    occ_close(c, cmd);
    c.segment();
    occ_seg_off = nullptr;
}
/// A command buffer replayed in parallel (replay_handle, before its dry pass; the replay thread, replay_mu): the replay's
/// counting given up, its query ended in cmd (the segments record what follows, a small one in cmd's open pass): a report
/// after it is measured only from a reset of its own
void occ_serial_give_up(VkCommandBuffer cmd) {
    occ::Counter& c = occ_ctr();
    occ_close(c, cmd);
    c.segment();
}
/// NOP_RESET_COUNTER of SAMPLES_PASSED, on the thread recording cmd (not the dry pass)
void occ_reset(VkCommandBuffer cmd) {
    occ::Counter& c = occ_ctr();
    occ_close(c, cmd);
    int slot;
    const uint64_t serial = occ_serial_of(cmd, &slot);
    c.reset(slot, serial, slot >= 0 ? occ_slots[slot].used : 0);
}
/// NOP_REPORT_COUNTER of SAMPLES_PASSED, on the thread recording cmd (not the dry pass): what the queries since the reset
/// counted, when whole, goes with the recording, its count to be written once the recording is done. pos: the report's
/// place in the stream (occ_pos); writable false: its count word is a clear flag (not written, but the counting goes on)
void occ_report_measure(VkCommandBuffer cmd, uint64_t addr, uint64_t pos, bool writable) {
    occ::Counter& c = occ_ctr();
    occ_close(c, cmd);
    int slot;
    const uint64_t serial = occ_serial_of(cmd, &slot);
    occ::Rep rep;
    bool keep_now = false;
    const occ::Counter::Outcome o = c.report(occ_keep.load(std::memory_order_relaxed), serial,
                                             c.slot >= 0 && c.slot == slot ? occ_slots[c.slot].used : 0, &rep, &keep_now);
    if (keep_now && !occ_keep.exchange(true))
        logf("vk: occlusion queries: samples passed reported twice without a reset: counting goes on past reports from now on");
    if (o == occ::Counter::kMeasured && writable) {   // (its slot is the recording being made here: not sealed yet)
        rep.addr = addr, rep.pos = pos, rep.present = occ_presents.load(std::memory_order_relaxed);
        occ_slots[c.slot].reps.push_back(rep);
    }
    std::lock_guard lk(occ_mu);
    if (o != occ::Counter::kMeasured) occ_writers.settle(addr, pos);   // (no count comes: a condition reads memory, as before)
    switch (o) {
    case occ::Counter::kMeasured: occ_st.measured++, occ_st.gated += rep.gated ? 1 : 0; break;
    case occ::Counter::kNoReset: occ_st.no_reset++; break;
    case occ::Counter::kDouble: occ_st.doubles++; break;
    case occ::Counter::kIncomplete:
        occ_st.incomplete++;
        (c.why == occ::Counter::kOtherCmd ? occ_st.inc_other_cmd : c.why == occ::Counter::kFull ? occ_st.inc_full
         : c.why == occ::Counter::kColour ? occ_st.inc_colour : occ_st.inc_skipped)++;   // ((Triforce, 11-22, GPUWORK-01) kColour)
        break;
    }
}
/// (occ_mu held, the placeholder's write right after it) A samples-passed report written at the replay, in stream order (dry:
/// by a parallel replay's dry pass; flag: its count word a clear flag nvn_native.c wrote, left alone): the newest report at
/// its address from now on, and whether its count is to be written there once read back. value: what the replay writes in
/// the count word (the placeholder: a count goes in only over it). (lab) Without RX_VK_OCC_QUERY=1, only for a report
/// placed in a phase of the knob occq: the queries run in every phase, a flip at any frame is safe
void occ_placed(uint64_t addr, uint64_t pos, bool dry, bool flag, uint64_t value) {
    occ_st.reports++;
    occ_st.in_segments += dry ? 1 : 0;
    // ((Triforce, 11-21) the distinct addresses, counted only for the log line's "addresses this period", only when asked:
    // RX_VK_OCC_DISTINCT=1. A probe into a 1 MB table at every report was 1% of the Presentation Thread; off, the line says 0)
    static const bool distinct_on = getenv("RX_VK_OCC_DISTINCT") && atoi(getenv("RX_VK_OCC_DISTINCT")) != 0;
    if (distinct_on) occ_distinct.note(addr);
    occ_sites.reported(addr);
    bool write = !flag;
    if (flag) occ_st.flagged++;
    else if (occ::listed(occ_skip, addr)) occ_st.skipped++, write = false;
    else if (!occ_env_real && !lab_ab::on("occq")) occ_st.fixed++, write = false;
    occ_writers.placed(addr, pos, occ_presents.load(std::memory_order_relaxed), write, value);
}
/// A record rewritten in the stream (the replay thread, in stream order: the serial replay or the dry pass): a report of
/// another counter type at addr, or a small buffer clear of [addr, addr + size) the replay applies on the CPU. The
/// samples-passed reports there are no longer the newest: their counts are not written over it, and a condition reads
/// memory, as before (NX2navi vk_exec_xfer.c: "the last report to addr decides", clear_small). occ_mu held, the record's
/// write with it: no count lands after it
void occ_rewritten(uint64_t addr, uint64_t size, bool report) {
    occ_st.rewritten += report ? (occ_writers.erase(addr) ? 1 : 0) : occ_writers.cleared(addr, addr + size);
}
/// A render condition over the words at addr and addr + 16 (the replay thread, in stream order with the placements: the
/// serial replay or the dry pass, whose answers the segments take; not one snapped at record, HOS_COND_RECORD's test).
/// *enabled: the replay's answer from memory, as before; it renders instead when a word's newest report is a samples-passed
/// one whose count is still to come (unknown, NX2navi's cond_enabled), and stays the answer from memory when a word's
/// count was written (a 0 skips) or none comes (occ::cond_decide). Only in RX_VK_OCC_QUERY=1 or the lab knob's phases;
/// RX_VK_OCC_COND=0: such a condition always renders. x, y: the words, read again under occ_mu when a count was written
// ((Triforce, 12-03) RX_VK_OCC_WAIT (default on; 0: off, as before): a render condition on a samples-passed word whose count is
// still to come, from a recording already submitted, waits for that recording on the recordings' timeline (100 ms at most)
// and reads the count written then, instead of rendering for "not known". The game draws an object of frame N under the
// count of its query in frame N-1; with the game one frame ahead of the GPU (host/nvn_native.c HOS_SYNC_AHEAD_LR) the replay
// reaches frame N while the GPU may still be on N-1's queries, and an object whose count is 0 was drawn one frame and skipped
// the next: at his save's Lake Hylia arrival the water stepped every frame for ~4 s (43 cell blinks; 0 with the counts off).
// The recording waited for is frame N-1's own, done well before the frame's end. A report in a recording not submitted yet
// (sealed) has nothing to wait for: it renders, as before
bool occ_wait_on() {
    static const bool v = !getenv("RX_VK_OCC_WAIT") || atoi(getenv("RX_VK_OCC_WAIT")) != 0;
    return v;
}
std::atomic<int64_t> st_occw_asked{0}, st_occw_waited{0}, st_occw_ns{0}, st_occw_unsealed{0}, st_occw_timeouts{0};
void occ_wait_pending(uint64_t addr, int mode, uint64_t& x, uint64_t& y, bool* enabled) {
    uint64_t seq = 0;
    {
        std::lock_guard lk(occ_mu);
        const int64_t now = occ_presents.load(std::memory_order_relaxed);
        if (occ_writers.word(addr, now) != occ::Writers::kPendingSrc && occ_writers.word(addr + 16, now) != occ::Writers::kPendingSrc)
            return;
        st_occw_asked.fetch_add(1, std::memory_order_relaxed);
        for (int i = 0; i < kRecordings; i++) {
            const OccSlot& sl = occ_slots[i];
            if (!sl.sealed || !sl.seq || sl.reps.empty() || sl.seq <= seq) continue;
            for (const occ::Rep& r : sl.reps)
                if (r.addr == addr || r.addr == addr + 16) {
                    seq = sl.seq;
                    break;
                }
        }
    }
    if (!seq || !rec_timeline) {
        st_occw_unsealed.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    uint64_t done = 0;
    vkGetSemaphoreCounterValue(dev.device, rec_timeline, &done);
    if (done < seq) {
        const auto t0 = std::chrono::steady_clock::now();
        queue_flush_for(FR_WAIT, 100000000ull);   // (RX_VK_RECORDER_PARTS: its part on the queue)
        VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
        wi.semaphoreCount = 1, wi.pSemaphores = &rec_timeline, wi.pValues = &seq;
        if (vkWaitSemaphores(dev.device, &wi, 100000000ull) != VK_SUCCESS) st_occw_timeouts.fetch_add(1, std::memory_order_relaxed);
        st_occw_waited.fetch_add(1, std::memory_order_relaxed);
        st_occw_ns.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(),
                             std::memory_order_relaxed);
    }
    occ_harvest_done(occ::Stats::kAtWait);
    host->gpu_read(addr, &x, 8);   // (the words again: the count written now is what memory holds)
    host->gpu_read(addr + 16, &y, 8);
    *enabled = mode == 0 ? x == y : x != y;
    static std::atomic<int64_t> said{0};
    const int64_t p = occ_presents.load(std::memory_order_relaxed);
    if (p - said.load(std::memory_order_relaxed) >= 3000) {
        said.store(p, std::memory_order_relaxed);
        const int64_t w = st_occw_waited.exchange(0);
        logf("vk: occlusion conditions on a count still to come (RX_VK_OCC_WAIT, 3000 presents): %lld asked, %lld waited for their "
             "recording (%.3f ms each, %lld past 100 ms), %lld in a recording not submitted (rendered)", (long long)st_occw_asked.exchange(0),
             (long long)w, w ? st_occw_ns.exchange(0) / 1e6 / (double)w : 0.0, (long long)st_occw_timeouts.exchange(0),
             (long long)st_occw_unsealed.exchange(0));
    }
}
void occ_cond(const NvnState& s, uint64_t addr, int mode, uint64_t& x, uint64_t& y, bool* enabled) {
    if (occ_wait_on() && (occ_env_real || lab_ab::on("occq"))) occ_wait_pending(addr, mode, x, y, enabled);   // (RX_VK_OCC_WAIT, above)
    occ_cond_off = nullptr;
    std::lock_guard lk(occ_mu);
    const int64_t now = occ_presents.load(std::memory_order_relaxed);
    const occ::Writers::Src sx = occ_writers.word(addr, now), sy = occ_writers.word(addr + 16, now);
    if (sx == occ::Writers::kNone && sy == occ::Writers::kNone) return;   // (no samples-passed report: as before)
    const bool active = occ_env_real || lab_ab::on("occq");
    const bool gated = sx == occ::Writers::kGatedSrc || sy == occ::Writers::kGatedSrc;   // (11-22: a skip's count, Counter::gate)
    if (active && (sx == occ::Writers::kWrittenSrc || sy == occ::Writers::kWrittenSrc || gated)) {
        // (read again under occ_mu: a count written between the replay's read and here is what memory holds now)
        host->gpu_read(addr, &x, 8);
        host->gpu_read(addr + 16, &y, 8);
        *enabled = mode == 0 ? x == y : x != y;
    }
    const occ::Cond c = occ::cond_decide(*enabled, sx, sy, active, occ_cond_on, occ_gate_on);
    occ_st.cond(c.kind);
    occ_st.cond_gated_read += active && gated ? 1 : 0;
    *enabled = c.enabled;
    if (c.kind == occ::Cond::kWrittenOff) occ_cond_off = &s;
    static int64_t seen = 0, logged = 0;
    if (occ_log_cond && seen++ % 499 == 0 && logged < 300) {
        logged++;
        logf("vk: occlusion condition at %#llx mode %d: %llu (%s) vs %llu (%s): %s (present %lld)", (unsigned long long)addr,
             mode, (unsigned long long)x, occ::src_name(sx), (unsigned long long)y, occ::src_name(sy),
             c.kind == occ::Cond::kUnknown ? "renders, a count pending"
             : c.kind == occ::Cond::kGated ? "renders, a count over a draw a written count skipped (RX_VK_OCC_GATE=1)"
             : c.kind == occ::Cond::kForced ? "renders (RX_VK_OCC_COND=0)"
             : c.kind == occ::Cond::kBase ? (c.enabled ? "on, as before (knob occq off)" : "off, as before (knob occq off)")
             : c.kind == occ::Cond::kWrittenOff ? "SKIPS, from a written count"
             : c.kind == occ::Cond::kWrittenOn ? "renders, from a written count"
             : (c.enabled ? "on, from memory" : "off, from memory"),
             (long long)now);
    }
}
/// The draw, dispatch or clear the replay thread passes with rendering off (the serial replay or the dry pass): one a
/// written count's condition skips, counted for the line
void occ_skip_note(const NvnState& s, bool clear) {
    if (s.render_enabled || occ_cond_off != &s) return;
    (clear ? occ_skips_clear : occ_skips_draw).fetch_add(1, std::memory_order_relaxed);
}
/// (11-22) A draw the thread recording it passes with rendering off (the serial replay or a segment's thread, not the dry
/// pass): when a written count's condition turned it off, the samples-passed count it is in, if any, is gated (Counter::gate:
/// NVN counts nothing for it, and the count says what the skip did, not what the object shows). worker: a segment's, whose
/// condition the dry pass told it (occ_seg_off)
void occ_gate_note(const NvnState& s, bool worker) {
    if (s.render_enabled || s.raster_discard || (worker ? occ_seg_off : occ_cond_off) != &s) return;
    occ_ctr().gate(occ_keep.load(std::memory_order_relaxed));
}
/// ((Triforce, 11-22, the performance audit's GPUWORK-01, after Source A's) RX_VK_OCC_DEPTH_ONLY=1, or the lab's "occdepth"
/// phases: a count is given up at its window's first draw that writes colour (occ_draw_colour). Off unless set: fewer
/// objects are culled with it, and whether the GPU time it saves is worth that is for a measurement to say. And what is
/// counted either way, for the line: the windows that met a colour draw, the colour draws recorded under an open query
/// (in 64s, from each thread), the counts given up
bool occ_depth_only() {
    static const bool env = getenv("RX_VK_OCC_DEPTH_ONLY") && atoi(getenv("RX_VK_OCC_DEPTH_ONLY")) != 0;
    return env || lab_ab::on("occdepth");
}
std::atomic<int64_t> occ_colour_windows{0}, occ_colour_open{0}, occ_colour_lost{0};
/// Once a present: the sealed recordings done read; Writers' addresses not reported for occ::kKeepAge presents pruned every
/// 60, and the line every 600 presents (and the first 64 report addresses at its 1st and every 10th)
void occ_present_tick() {
    static int64_t n = 0, lines = 0;
    occ_presents.store(presents_now, std::memory_order_relaxed);
    occ_harvest_done(occ::Stats::kAtPresent);
    if (++n % 60) return;
    std::lock_guard lk(occ_mu);
    occ_writers.prune(presents_now, occ::kKeepAge);
    if (n % 600) return;
    occ_st.addrs = occ_distinct.take();
    occ_st.draws_skipped = occ_skips_draw.exchange(0, std::memory_order_relaxed);
    occ_st.clears_skipped = occ_skips_clear.exchange(0, std::memory_order_relaxed);
    char line[2048];
    occ_st.line(line, sizeof line, 600, occ_writers.size());
    // (the log's lines hold about 1000 characters: the line in two, at its render conditions)
    if (char* cut = strstr(line, " Render conditions")) {
        *cut = 0;
        logf("%s", line);
        logf("vk: occlusion queries (RX_VK_OCC_QUERY), 600 presents (2): %s", cut + 1);
    } else {
        logf("%s", line);
    }
    // ((Triforce, 11-22, the performance audit's GPUWORK-01) the colour draws in counting windows, a line of their own)
    occ_st.colour_windows = occ_colour_windows.exchange(0, std::memory_order_relaxed);
    occ_st.colour_open = occ_colour_open.exchange(0, std::memory_order_relaxed);
    occ_st.colour_lost = occ_colour_lost.exchange(0, std::memory_order_relaxed);
    occ_st.colour_line(line, sizeof line, 600, occ_depth_only());
    logf("%s", line);
    occ_st.gated_line(line, sizeof line, 600, occ_gated_visible);   // ((Triforce, 11-24) the gated zeros, a line of their own)
    logf("%s", line);
    if (lines++ % 10 == 0) occ_sites.log([](const char* l) { logf("%s", l); });
    occ_st = occ::Stats{};
}
} // namespace
bool occ_live = false;   // (vk_draw.h: RX_VK_OCC_QUERY's queries run)
void occ_draw_enter() { occ_ctr().draw_enter(occ_keep.load(std::memory_order_relaxed)); }
void occ_draw_issued() { occ_ctr().draw_issued(occ_keep.load(std::memory_order_relaxed)); }
bool occ_counting_now() { return occ_live && occ_ctr().counting(occ_keep.load(std::memory_order_relaxed)); }   // ((Triforce, PIPE-29))
/// ((Triforce, 11-22, the performance audit's GPUWORK-01, after Source A's) A draw that writes colour, its pass open, before
/// occ_draw_begin (vk_draw.cpp draw). Counted for the line; and with RX_VK_OCC_DEPTH_ONLY the count is given up there: its
/// open query ends before this draw, inside the pass it began in, no query begins again until the next reset
/// (Counter::may_begin), and its report is incomplete, so the record keeps 4096 and what it gates is drawn
void occ_draw_colour(VkCommandBuffer cmd) {
    occ::Counter& c = occ_ctr();
    const occ::Counter::Colour m = c.colour_draw(occ_keep.load(std::memory_order_relaxed), occ_depth_only());
    if (m.first) occ_colour_windows.fetch_add(1, std::memory_order_relaxed);
    if (m.open) {
        static thread_local uint32_t batch = 0;
        if (++batch == 64) occ_colour_open.fetch_add(64, std::memory_order_relaxed), batch = 0;
    }
    if (!m.lose) return;
    occ_close(c, cmd);
    c.lose_colour();
    occ_colour_lost.fetch_add(1, std::memory_order_relaxed);
}
void occ_draw_begin(VkCommandBuffer cmd) {
    occ::Counter& c = occ_ctr();
    const bool keep = occ_keep.load(std::memory_order_relaxed);
    if (!c.may_begin(keep)) return;
    int slot;
    if (!c.begin(keep, occ_serial_of(cmd, &slot))) return;
    OccSlot& sl = occ_slots[c.slot];
    if (sl.used >= kOccPerSlot) return c.full();
    c.open = (int)sl.used++;
    vkCmdBeginQuery(cmd, occ_pool, (uint32_t)c.slot * kOccPerSlot + (uint32_t)c.open, occ_flags);
    occ_open_here = true;
}
bool occ_counting() { return occ_ctr().open >= 0; }   // ((Triforce, 11-22, DESC-82) the census's question, vk_draw.h)
void occ_pass_end(VkCommandBuffer cmd) {   // (a pass of this thread's: only where this thread began the query open now. The
    if (occ_open_here) occ_close(occ_ctr(), cmd);   // replay's counting is under replay_mu, which a pass's end may not hold)
}
namespace {
/// The next recording slot, begun, for the submission that will signal value
Recording& begin_recording(uint64_t value) {
    static const bool occ_on = (occ_live = occ_init());   // (Triforce: RX_VK_OCC_QUERY, once; off: nothing below runs)
    (void)occ_on;
    Recording& r = recordings[recording_index];
    recording_index = (recording_index + 1) % kRecordings;
    if (r.value) {
        PROF(PROF_SLOTWAIT);
        const auto t0 = std::chrono::steady_clock::now();
        const bool ran = recording_wait(r);
        st_wait_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
        gpu_time_collect(r, ran);
        gprof_collect(r.slot);
    }
    texture_upload_pieces_free(r.pieces);   // ((Triforce) its last use's upload pieces: done with it, or never sent)
    if (occ_live) occ_before_begin(r);   // (Triforce: its counts read and written, RX_VK_OCC_QUERY)
    r.segment = false; r.seg_unbegun = false;
    // ((Triforce) RX_VK_RECORDER_PARTS: the slot's own resets and begins below without the wait for the recorder, once it is past
    // the slot's last end and submit (vk_recorder.h OwnSlot); otherwise, and without the hand-off, they wait as before)
    rec::slot_begin(rec_end_pos[r.slot]);
    {
    rec::OwnSlot own;
    vkResetCommandPool(dev.device, r.pool, 0);
    vkResetCommandPool(dev.device, r.upload_pool, 0);
    // ((Triforce, 11-21, the performance audit's REPLAY-04) the slot's descriptor pools reset here, where the recorder has
    // nothing held (the resets above waited for it): after the packets below they were a wait at every recording's start)
    draw_slot_reset(r.slot);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(r.cmd, &bi);
    vkBeginCommandBuffer(r.upload, &bi);
    }
    rec::slot_done();
    if (occ_live) occ_slot_begin(r);   // (Triforce: its block of occlusion queries reset in it)
    gpu_time_begin(r);
    gprof_begin_recording(r.slot, r.cmd, r.upload);
    checkpoint_mark(r.cmd, value, 'r');   // ((Triforce) RX_VK_CHECKPOINTS: a recording's start, its end below: checkpoint_kinds.h)
    r.value = value;
    const uint64_t done = completed();
    memory_recording_value(value, done);
    {   // ((Triforce, RX_VK_GPU_WRITE_HISTORY) a load submits for seconds between presents: its finished writes every 32 recordings)
        static uint64_t recordings;
        if ((++recordings & 31) == 0) texture_complete_writes(done);
    }
    texture_begin_recording(r.upload, value);
    draw_begin_recording(r.slot, r.cmd, value);
    return r;
}
/// (Triforce, lab, RX_VK_FT) a thread that says when the GPU has finished each part of the traced frames: the timeline of
/// the recordings looked at in a tight loop while the trace is on (one core for those frames)
void ft_gpu_watch_start() {
    static std::once_flag once;
    std::call_once(once, [] {
        std::thread([] {
            uint64_t last = 0, lastv = 0;
            auto quiet = std::chrono::steady_clock::now();
            for (;;) {
                uint64_t s = 0, v = 0;
                if (rec_timeline) vkGetSemaphoreCounterValue(dev.device, rec_timeline, &s);
                vkGetSemaphoreCounterValue(dev.device, timeline, &v);
                if (s != last || v != lastv) {
                    vk_ft("gpu done seq %llu value %llu", (unsigned long long)s, (unsigned long long)v);
                    last = s, lastv = v;
                }
                if (vk_ft_on()) quiet = std::chrono::steady_clock::now();
                else if (std::chrono::steady_clock::now() - quiet > std::chrono::milliseconds(60)) break;
                for (int i = 0; i < 40; i++) _mm_pause();
            }
        }).detach();
    });
}
/// ((Triforce) The game reads what the GPU wrote into its memory once the timeline reaches the submission; waiting on the host
/// makes it visible to the device only (a fence's or a semaphore's access scope is device access), so each recording ends with
/// a memory dependency into the host's reads
void host_read_barrier(VkCommandBuffer cmd) {
    VkMemoryBarrier2 b{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    b.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, b.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT, b.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    VkDependencyInfo d{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    d.memoryBarrierCount = 1, d.pMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &d);
}
bool tail_early_record(Recording& r);   // ((Triforce) the early tail, below maybe_split)
/// part: ((Triforce) a part of the recording, which goes on in another (maybe_split, tail_begin, a parallel replay's setup): the
/// submissions finished in it are known to a wait for a write-back only at the submit that ends it, wb_rec_wait.h Finished)
// ((Triforce) RX_VK_RECORDER_PARTS) A part's end and submit as submit_recording decides them, for the recorder thread to make
struct PartSubmit {
    Recording* r;
    uint64_t value;    // (the timeline value it signals, when signal_value)
    uint64_t seq;      // (its number on the recordings' timeline; 0: none)
    bool uploads, signal_value;
    bool in_submit;    // (submit_depth > 0 on the replay's thread: RX_VK_BATCH=parts' hold, barrier_rules.h batch_hold)
};
bool post_part_submit(const PartSubmit& s);   // (below)
void submit_recording(Recording& r, bool signal_value = true, uint64_t signal_at = 0, bool part = false) {
    // ((Triforce) RX_VK_EVENT_BARRIER: an event's write still held goes in before the recording ends. Every end the replay makes
    // writes them before its write-backs (event_writes_flush): this is in case another comes, which the log names)
    if (event_writes_held(r.cmd)) {
        static int told;
        if (told++ < 4) logf("vk: an event's write was still held at a recording's end: written there, after its write-backs");
        end_pass(r.cmd), full_barrier(r.cmd, "barrier (an event's held write, at its recording's end)");
    }
    draw_end_recording(r.cmd);   // ((Triforce, 12-05) its depth images home: depth_layouts.h)
    draw_flush_recording(r.slot);
    bool uploads = texture_uploads_recorded();
    // ((Triforce) the early tail: a tail's event words after its uploads and ahead of its commands, in its upload command buffer,
    // which then goes to the queue)
    if (tail_early_record(r)) uploads = true;
    split_part_submitted(r.cmd, uploads);   // ((Triforce) RX_VK_SPLIT_BARRIER's count)
    gprof_submitted(r.slot, uploads);
    checkpoint_mark(r.cmd, r.value, 'z');   // ((Triforce) RX_VK_CHECKPOINTS: all of the recording before it, its write-backs too)
    gpu_time_end(r, uploads);
    occ_copy_slot(r);   // ((Triforce) RX_VK_OCC_COPY)
    host_read_barrier(r.cmd);
    // ((Triforce) Threaded rendering's recorder, RX_VK_RECORDER_PARTS: the recording's two ends and its submit go to the recorder
    // thread after its packets (post_part_submit, below), and the replay goes on into the next part at once. Only a plain one:
    // not with upload pieces (sent each alone, below) nor the lazy write-back (its decisions are the replay's, at the submit)
    const bool post = rec::parts_wanted() && r.pieces.empty() && !memory_lazy_running();
    if (!post) {
    vkEndCommandBuffer(r.upload);
    vkEndCommandBuffer(r.cmd);
    // ((Triforce) the pieces its upload command buffer went on in (a long run of ASTC uploads, vk_texture.cpp upload_piece_next),
    // ended: sent below, each a submission of its own. The upload's end timestamp above is in its first command buffer, so
    // such a recording's upload time reads short)
    texture_upload_pieces(r.upload, r.pieces);
    }
    VkSemaphoreSubmitInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    signal.semaphore = timeline;
    signal.value = signal_at ? signal_at : r.value;
    signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkCommandBufferSubmitInfo cb[2]{{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO}, {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO}};
    uint32_t n = 0;
    if (uploads) cb[n++].commandBuffer = r.upload;
    cb[n++].commandBuffer = r.cmd;
    VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    si.commandBufferInfoCount = n;
    si.pCommandBufferInfos = cb;
    VkSemaphoreSubmitInfo signals[2] = {signal, {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO}};
    uint32_t nsig = signal_value ? 1 : 0;
    uint64_t seq = 0;
    if (rec_timeline) {   // (and its number on the recordings' timeline; every caller holds replay_mu: in order)
        seq = ++rec_seq;
        signals[nsig].semaphore = rec_timeline;
        signals[nsig].value = seq;
        signals[nsig].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        nsig++;
    }
    // ((Triforce) the recording made known to the waiters: before the queue's lock with batching off or RX_VK_PEND_HELD=0, as
    // before; else under it, once the submit is held with pend_held raised, or before the submit when it goes straight to the
    // queue. rec_map_mu takes no other lock inside it)
    const auto register_recording = [&] {
        if (!seq) return;
        memory_part_submitted(seq);   // ((Triforce, 11-28) this part's batch of write-backs, by its number: before rec_map_mu)
        std::lock_guard mk(rec_map_mu);
        // (upstream #2419, behind RX_VK_REC_LAST: a submission recorded in parts maps its value to its LAST part. emplace keeps
        // the first, and a wait for the submission through wait_recorded comes back after its first part)
        const bool last_part = rb_fix(0);
        const auto finished_in = [&](uint64_t v) {
            auto it = value_rec.find(v);
            if (it == value_rec.end()) value_rec.emplace(v, seq);
            else if (last_part && it->second < seq) it->second = seq;
        };
        for (uint64_t v : rec_open_values) finished_in(v);
        fin_rec.submitted(rec_open_values, seq, !part);   // ((Triforce, wp20) a part's: noted at the recording's end)
        rec_parts_by_value.part_submitted(r.value, seq, part);   // ((Triforce, 11-27) every part, for a readback's wait: readback_rec_wait)
        if (r.value) finished_in(r.value);
        rec_open_values.clear();
        // (RX_VK_FENCE_POLL_FAST: after value_rec has them, under rec_map_mu, so a poll that sees the mark finds the recording)
        for (uint64_t v : rec_open_qvalues) whole_val[v & (kWholeSlots - 1)].store(v, std::memory_order_release);
        rec_open_qvalues.clear();
        while (value_rec.size() > 8192) value_rec.erase(value_rec.begin());
    };
    const bool batching = batch_on(), registered_late = batching && pend_held_on() && !post;
    if (!registered_late) register_recording();
    si.signalSemaphoreInfoCount = nsig;
    si.pSignalSemaphoreInfos = nsig ? signals : nullptr;
    // ((Triforce) RX_VK_RECORDER_PARTS: made known to the waiters above, before its submit; a waiter's flush waits for the parts
    // handed over first (queue_flush_for), so it finds it held or sent)
    if (post) {
        if (post_part_submit({&r, signal.value, seq, uploads, signal_value, submit_depth > 0})) return;
        vkEndCommandBuffer(r.upload);   // (not taken: made here, as without the hand-off)
        vkEndCommandBuffer(r.cmd);
    }
    // (Triforce, RX_VK_OCC_QUERY: once on the queue, its occlusion queries are the readers', by seq. Declared before the lock
    // below, so run after it is let go: occ_mu is never taken with dev.present_mu held)
    struct OccSeal {
        Recording& rec;
        uint64_t at;
        ~OccSeal() {
            if (occ_live && rec.submitted) occ_seal(rec, at);
        }
    } occ_sealed{r, seq};
    std::lock_guard lk(dev.present_mu);   // (one queue: submits and presents take turns)
    if (!r.pieces.empty()) {
        // ((Triforce) its uploads and their pieces first, each alone, after everything held; its commands follow as ever, held
        // or sent at once, without the upload command buffer)
        queue_flush_locked();
        std::vector<VkCommandBuffer> alone;
        pieces_alone(alone, uploads ? r.upload : VK_NULL_HANDLE, r.pieces, 0, r.pieces.size());
        submit_alone_locked(alone.data(), alone.size());
        n = 0;
        cb[n++].commandBuffer = r.cmd;
        si.commandBufferInfoCount = n;
    }
    if (batch_on()) {
        // ((Triforce) RX_VK_BATCH=parts: a part (no value of its own to signal) is not held; it goes with the ones held before it)
        const barrier_rules::Batch way = batch_way();
        const bool hold = barrier_rules::batch_hold(way, !signal_value, submit_depth > 0);
        if (hold || !pend.cbs.empty()) {
            if (pend.cbs.empty()) batch_next++, pend_since = std::chrono::steady_clock::now();
            for (uint32_t i = 0; i < n; i++) pend.cbs.push_back(cb[i]);
            if (signal_value) pend.signal = std::max(pend.signal, signal.value), pend.any_signal = true;
            if (seq) pend.rec = std::max(pend.rec, seq);
            pend.recs++;
            pend_held.store(true, std::memory_order_release);
            if (registered_late) register_recording();   // ((Triforce) RX_VK_PEND_HELD: a waiter that finds it finds it held)
            r.batch = batch_next;
            r.submitted = true;
            // (RX_VK_BATCH_MAX=<command buffers>: held at most this many, default 32; RX_VK_BATCH=parts: recordings, default 4)
            static const size_t cap = getenv("RX_VK_BATCH_MAX") ? (size_t)std::max(1, atoi(getenv("RX_VK_BATCH_MAX")))
                                                                : way == barrier_rules::Batch::Parts ? 4 : 32;
            if (barrier_rules::batch_flush(way, hold, way == barrier_rules::Batch::Parts ? pend.recs : pend.cbs.size(), cap))
                flush_reason = hold ? FR_CAP : FR_OTHER, queue_flush_locked();
            // ((Triforce, 11-22, SYNC-09) RX_VK_BATCH_IDLE=1: what is still held goes now while the GPU has nothing left)
            if (barrier_rules::batch_idle(way, !pend.cbs.empty(), batch_idle_on()) && batch_gpu_idle()) flush_reason = FR_IDLE, queue_flush_locked();
            memory_lazy_submitted();   // (Triforce, lazy write-back: on the queue as far as a payment is concerned: it flushes first)
            return;
        }
    }
    if (registered_late) register_recording();   // ((Triforce) RX_VK_PEND_HELD: not held, straight to the queue below)
    PROF(PROF_QSUBMIT);
    VkSemaphoreSubmitInfo bind_wait;   // (Triforce: after the memory of the mirrors' new pieces is bound, vk_memory.cpp)
    if (memory_mirror_bind_wait(&bind_wait)) si.waitSemaphoreInfoCount = 1, si.pWaitSemaphoreInfos = &bind_wait;
    late_fix_flush_locked();   // ((Triforce) RX_VK_LATE_QUEUE: the late pages' fixes before anything goes to the queue)
    const bool bg_import = memory_bg_importing() > 0;   // ((Triforce) the stall line's: a submit beside a background import)
    const auto qs0 = bg_import ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    si.pNext = reflex_submit_id(si.pNext);   // ((Triforce) 11-24, NVIDIA Reflex: the game frame this work belongs to, vk_reflex.h)
    VkResult res = vkQueueSubmit2(dev.queue, 1, &si, r.fence);
    if (res != VK_SUCCESS) res = submit_again(res, si, r.fence);   // (refused for want of memory: made again, submit_retry.h)
    if (vk_ft_on()) {
        ft_gpu_watch_start();
        vk_ft("part sent seq %llu value %llu%s%s", (unsigned long long)seq, (unsigned long long)signal.value, signal_value ? " (signals it)" : "",
              uploads ? " +uploads" : "");
    }
    if (bg_import || memory_bg_importing() > 0) {
        stall_ct.qs_bg.fetch_add(1, std::memory_order_relaxed);
        if (bg_import)
            stall_ct.qs_bg_ns.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - qs0).count(),
                                        std::memory_order_relaxed);
    }
    r.submitted = res == VK_SUCCESS;
    if (r.submitted && signal_value) note_queue_top(signal.value);   // (Triforce: the stall line's)
    static int failures;
    if (res != VK_SUCCESS && failures++ < 8) logf("vk: submit %llu failed (%d)", (unsigned long long)r.value, (int)res);
    if (res == VK_ERROR_DEVICE_LOST) device_lost();
    memory_lazy_submitted();   // (Triforce, lazy write-back: what was paid before this submit gets its rest; nothing with it off)
}

// ((Triforce) Threaded rendering's recorder, RX_VK_RECORDER_PARTS) A part's two ends and its submit as submit_recording decided
// them, made by the recorder thread in the ring's order after the part's packets (post_part): the producer goes on into the next
// part at once. What it does under the queue's lock is what submit_recording does for a recording with no upload pieces (held
// with RX_VK_BATCH, or sent after the mirrors' binds and the late pages' fixes, made again when refused), then its occlusion
// queries sealed with the lock let go. On the recorder its ends and submit wait for nothing (vk_recorder.h boundary)
void part_submit(const PartSubmit& s) {
    Recording& r = *s.r;
    if (vkEndCommandBuffer(r.upload) == VK_ERROR_DEVICE_LOST) device_lost();
    if (vkEndCommandBuffer(r.cmd) == VK_ERROR_DEVICE_LOST) device_lost();
    VkSemaphoreSubmitInfo signals[2] = {{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO}, {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO}};
    uint32_t nsig = 0;
    if (s.signal_value) {
        signals[nsig].semaphore = timeline, signals[nsig].value = s.value, signals[nsig].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        nsig++;
    }
    if (s.seq) {
        signals[nsig].semaphore = rec_timeline, signals[nsig].value = s.seq, signals[nsig].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        nsig++;
    }
    VkCommandBufferSubmitInfo cb[2]{{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO}, {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO}};
    uint32_t n = 0;
    if (s.uploads) cb[n++].commandBuffer = r.upload;
    cb[n++].commandBuffer = r.cmd;
    VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    si.commandBufferInfoCount = n;
    si.pCommandBufferInfos = cb;
    si.signalSemaphoreInfoCount = nsig;
    si.pSignalSemaphoreInfos = nsig ? signals : nullptr;
    {
        std::lock_guard lk(dev.present_mu);   // (one queue: submits and presents take turns)
        bool held = false;
        if (batch_on()) {   // (as submit_recording holds one)
            const barrier_rules::Batch way = batch_way();
            const bool hold = barrier_rules::batch_hold(way, !s.signal_value, s.in_submit);
            if (hold || !pend.cbs.empty()) {
                if (pend.cbs.empty()) batch_next++, pend_since = std::chrono::steady_clock::now();
                for (uint32_t i = 0; i < n; i++) pend.cbs.push_back(cb[i]);
                if (s.signal_value) pend.signal = std::max(pend.signal, s.value), pend.any_signal = true;
                if (s.seq) pend.rec = std::max(pend.rec, s.seq);
                pend.recs++;
                pend_held.store(true, std::memory_order_release);
                r.batch = batch_next;
                r.submitted = true;
                static const size_t cap = getenv("RX_VK_BATCH_MAX") ? (size_t)std::max(1, atoi(getenv("RX_VK_BATCH_MAX")))
                                                                    : way == barrier_rules::Batch::Parts ? 4 : 32;
                if (barrier_rules::batch_flush(way, hold, way == barrier_rules::Batch::Parts ? pend.recs : pend.cbs.size(), cap))
                    flush_reason = hold ? FR_CAP : FR_OTHER, queue_flush_locked();
                if (barrier_rules::batch_idle(way, !pend.cbs.empty(), batch_idle_on()) && batch_gpu_idle())
                    flush_reason = FR_IDLE, queue_flush_locked();
                // (a wait that gave up on the parts before this one was held: its flush may have found nothing, and it waits for this)
                if (!pend.cbs.empty() && rec::take_flush_owed()) flush_reason = FR_WAIT, queue_flush_locked();
                held = true;
            }
        }
        if (!held) {
            VkSemaphoreSubmitInfo bind_wait;   // (after the memory of the mirrors' new pieces is bound, vk_memory.cpp)
            if (memory_mirror_bind_wait(&bind_wait)) si.waitSemaphoreInfoCount = 1, si.pWaitSemaphoreInfos = &bind_wait;
            late_fix_flush_locked();   // (RX_VK_LATE_QUEUE: the late pages' fixes before anything goes to the queue)
            VkResult res = vkQueueSubmit2(dev.queue, 1, &si, r.fence);
            if (res != VK_SUCCESS) res = submit_again(res, si, r.fence);   // (refused for want of memory: made again, submit_retry.h)
            r.submitted = res == VK_SUCCESS;
            if (r.submitted && s.signal_value) note_queue_top(s.value);
            static std::atomic<int> failures{0};
            if (res != VK_SUCCESS && failures++ < 8) logf("vk: submit %llu failed (%d)", (unsigned long long)r.value, (int)res);
            if (res == VK_ERROR_DEVICE_LOST) device_lost();   // (the recorder's too: the report, then the process ends)
        }
    }
    if (occ_live && r.submitted) occ_seal(r, s.seq);   // (occ_mu never with dev.present_mu held)
}
/// ((Triforce) RX_VK_RECORDER_PARTS) The part's end and submit to the recorder thread (rec::post_part), its number kept for the
/// slot's reuse. False when the recorder did not take it (no ring, a queue lock held here, a parallel replay's segments): the
/// caller makes it itself, as without the hand-off
bool post_part_submit(const PartSubmit& s) {
    const uint64_t t = rec::post_part([s] { part_submit(s); });
    if (!t) return false;
    rec_ticket[s.r->slot] = t;
    rec_end_pos[s.r->slot] = rec::produced();   // (the ring's position after its end and submit: R is past it once they are made)
    return true;
}

// ---- NVN state (the draw path's, vk_state.h) ----
NvnState state;
// (each of the game's queues has one of its own, as the console's channels do: their command buffers are replayed in
// turns at their event waits (submit_job), and one's draws went on with what another's had set. A queue seen first
// starts from the state the replay was at, as all of them did before. The queue-less replays (RX_VK_ASYNC=0, the
// bench) keep the one above. RX_VK_QUEUE_STATE=0: one for all of them, as before.)
std::unordered_map<uint64_t, NvnState> qstates;
NvnState* cur_state = &state;
bool queue_state_on() {
    static const bool v = !getenv("RX_VK_QUEUE_STATE") || atoi(getenv("RX_VK_QUEUE_STATE")) != 0;
    return v;
}
/// The state the replay goes on with: its queue's. (The draw path's caches made afresh: they are keyed on the state's
/// counters, which the queues' states share no order of.)
void use_queue_state(uint64_t queue) {
    NvnState* s = &state;
    if (queue && queue_state_on()) {
        auto it = qstates.find(queue);
        if (it == qstates.end()) it = qstates.emplace(queue, *cur_state).first;
        s = &it->second;
    }
    if (s == cur_state) return;
    cur_state = s;
    static uint64_t gen_base = 0;
    gen_base += 1ull << 32;
    s->bind_gen = gen_base, s->rt_serial = gen_base;
    for (int k = 0; k < kNvnStages; k++) s->tex_gen[k] = gen_base, s->ssbo_gen[k] = gen_base;
}

/// (hookshot) payload's copy of a payload shorter than its type, rare: a function of its own, so that the compiler can't merge it
/// with the copy at the type's size into one call of memcpy with a chosen size (clang 23 does, at -O2)
[[gnu::noinline, gnu::cold]] void payload_short(void* v, const uint8_t* a, uint32_t bytes) { std::memcpy(v, a, bytes); }

template <class T>
T payload(const uint8_t* a, uint32_t bytes) {
    // (hookshot: a payload at least as long as T, nearly every one, is copied at T's size: a copy the compiler makes inline. A
    // variable size was a call of the C library's memcpy for every op replayed, a few percent of the Steam Deck's render thread,
    // where it shows as __memmove_avx_unaligned_erms)
    T v{};
    if (bytes >= sizeof v) [[likely]]
        std::memcpy(&v, a, sizeof v);
    else
        payload_short(&v, a, bytes);
    return v;
}

int64_t st_barriers, st_ub_updates, st_ub_overlays, st_submits;
std::map<int32_t, int64_t> st_barrier_flags;   // (the game's nvnCommandBufferBarrier bits: how many of each combination, the frame log)
std::mutex st_barrier_flags_mu;   // (a parallel replay's threads count their barriers too)
// ---- events in replay order: the values the stream's signals and the CPU's set, for the GPU's waits on them. The
// game's three queues order their work with events (a command buffer waits for another queue's to reach a stage);
// replayed on one queue in the order they were submitted, a waiter submitted before its signaller ran first ----
std::unordered_map<uint64_t, uint32_t> ev_values;
// (hookshot) The CPU's signals, while a replay holds replay_mu: the main thread stopped for it in nvnEventSignal, ~1.7 ms
// a frame of the critical path. They wait here for the replay's next look at the events (ev_cpu_apply).
std::mutex ev_cpu_mu;
std::vector<std::pair<uint64_t, uint32_t>> ev_cpu_pending;
std::atomic<bool> ev_cpu_any{false};
std::unordered_set<uint64_t> cpu_events;   // (events the CPU has signalled, nvnEventSignal; ev_cpu_mu)
// ((Triforce, 11-22, the performance audit's SYNC-29, after Source A's; settle_gate.h) For the reads' gate, RX_VK_SETTLE_GATE:
// the CPU's signals counted (event_signal_queued, after the signal is queued), the count the last finished look at the stopped
// queues began with (burst_begin notes it, burst_end publishes it after finish_recording), and whether a stopped queue waits
// on an event nothing has set, whose value is read from guest memory (update_blocked): a plain store there is seen by no count
std::atomic<uint64_t> ev_cpu_signals{0}, ev_cpu_settled{0};
std::atomic<bool> ev_wait_in_memory{false};
void ev_cpu_apply() {
    if (!ev_cpu_any.load(std::memory_order_acquire)) return;
    std::lock_guard lk(ev_cpu_mu);
    for (const auto& e : ev_cpu_pending) ev_values[e.first] = e.second, cpu_events.insert(e.first);
    ev_cpu_pending.clear();
    ev_cpu_any.store(false, std::memory_order_release);
}
int64_t st_waits_met, st_waits_unmet;
bool event_wait_met(uint32_t have, uint32_t mode, uint32_t want) {
    return mode == 0 ? have == want : (int32_t)(have - want) >= 0;   // (NVN: EQUAL, GEQUAL_WRAP)
}
using EvMap = std::unordered_map<uint64_t, uint32_t>;
uint32_t event_value_in(const EvMap& ev, uint64_t gpu) {   // (one the stream never set: as the CPU has it)
    auto it = ev.find(gpu);
    if (it != ev.end()) return it->second;
    uint32_t v = 0;
    host->gpu_read(gpu, &v, 4);
    return v;
}
thread_local bool suspend_ok = false;               // (a serial replay that stops at a wait not met: submit_job)
thread_local const uint8_t* suspend_at = nullptr;   // (the wait it stopped at)
// ---- a wait for an event the CPU signals that is met already when the replay reaches it ----
// The game writes part of a frame's data after it has submitted the frame's work, then signals the event that work waits
// for (OoT: the scene buffer's light grid, among others). The console's GPU reads memory after its wait. Here a queue that
// stopped at the wait gets a capture when it goes on (resume_queue). One that found the wait met went on with its submit's
// capture, and when the signal had come after that capture was begun, the frame was drawn with that data as it was before
// the game wrote it: the lit scene and Link dark for a frame (0 to 8 frames in 15,000 at Castle Town's gate, the frames
// where the signal came within ~60 us of the submit). Such a wait now stops there too, once, and schedule() lets it on at
// once through resume_queue and its capture. A signal made before the newest capture was begun needs none: what the game
// wrote up to it is in that capture. On the submitting thread's replay only: the replay thread's capture (RX_VK_ASYNC=1)
// is taken at the signal itself (event_signal_queued). RX_VK_MET_WAIT_CAPTURE=0: off, as before
std::unordered_map<uint64_t, uint64_t> ev_cpu_captures;   // (an event: memory_captures_begun at the CPU's last signal of it; ev_cpu_mu)
thread_local const uint8_t* met_resumed_at = nullptr;     // (the wait a resume starts at: not stopped at again)
int64_t st_met_stops;
bool async_on();
bool resume_capture_on() {   // (RX_VK_RESUME_CAPTURE=0: no capture when a queue goes on from a CPU event's wait)
    static const bool v = !getenv("RX_VK_RESUME_CAPTURE") || atoi(getenv("RX_VK_RESUME_CAPTURE")) != 0;
    return v;
}
bool met_wait_capture_on() {
    static const bool v = (!getenv("RX_VK_MET_WAIT_CAPTURE") || atoi(getenv("RX_VK_MET_WAIT_CAPTURE")) != 0) &&
                          resume_capture_on() && !async_on();
    return v;
}
/// Whether the CPU's last signal of this event came after the newest capture was begun: what the game wrote before that
/// signal may be in no capture yet
bool cpu_signal_uncaptured(uint64_t gpu) {
    const uint64_t begun = memory_captures_begun();   // (first: a signal made meanwhile counts as after it)
    std::lock_guard ek(ev_cpu_mu);
    const auto it = ev_cpu_captures.find(gpu);
    return it != ev_cpu_captures.end() && it->second >= begun;
}
uint64_t ts_anchor_ns = 0;   // (the last present's time: counter timestamps are scaled from it)
// (Triforce, 11-17) The game's dynamic resolution (Resolution Auto) measures a frame's GPU time as the difference of two timestamp
// reports, which the replay writes as it passes them, scaled by RX_VK_TS_SCALE (0.1) from the last present: 0.1 x the replay's
// wall time, under 1 ms where its threshold is ~16.4 ms, so Auto stayed at its top level (1536x864) on every card. Now the
// scale makes that difference the card's real time: the frames' measured GPU time (the recordings' timestamps, st_gpu_ns +
// st_gpu_up_ns) over the replay's wall time between the frame's first and last timestamp reports, both averaged over ~30
// presents. A card that cannot draw the frame in ~16.4 ms then gets the 3D stepped down, as on the console. Only the game's
// own controller reads these reports, and it runs only on Auto. RX_VK_DYNRES_GPU=0 (or RX_VK_TS_SCALE set): the fixed scale
uint64_t ts_first_ns = 0, ts_last_ns = 0;   // (this frame's first and last timestamp report, real clock)
double ts_ema_gpu_ns = 0, ts_ema_span_ns = 0, ts_dyn_scale = 0.1;
double ts_ema_behind_ns = 0;   // ((Triforce, 11-23) the host's waits for the GPU a present, averaged as the two above)
bool ts_gpu_limited = false;   // ((Triforce, 11-23) the card the frame's limit: ts_dyn_present, with its two thresholds)
int64_t ts_gpu_last = 0;
// (Triforce, 11-23) The frames' GPU time is the union of the recordings' intervals (gpu_busy.h): their sum counted the overlaps of
// AMD's early first timestamps again, and Auto stepped the 3D down on a card half idle. RX_VK_DYNRES_UNION=0: the sum, as before.
// The union alone was not enough: a recording that waits on the GPU for an event the CPU sets later (the stream's waits, ev_values)
// counts that wait as GPU time too, and on an RX 6700 XT with the replay the frame's limit the union came to 19.8 ms against a
// 5.9 ms span (11-22): the clock read the CPU's time as the card's. So while the replay does not wait for the GPU (no recording
// slot waited for: st_wait_ns, the GPU behind), the card is not the frame's limit, and the clock says at most the span; only a
// GPU that holds the replay back can step the 3D down. RX_VK_DYNRES_UNION=0 also takes this rule away
bool ts_dyn_union() {
    static const bool v = !(getenv("RX_VK_DYNRES_UNION") && atoi(getenv("RX_VK_DYNRES_UNION")) == 0);
    return v;
}
bool ts_dyn_on() {
    static const bool v = !getenv("RX_VK_TS_SCALE") && !(getenv("RX_VK_DYNRES_GPU") && atoi(getenv("RX_VK_DYNRES_GPU")) == 0);
    return v;
}
void ts_dyn_present() {   // (once a present, before the anchor moves)
    if (!ts_dyn_on()) return;
    const int64_t g = ts_dyn_union() ? gpu_busy_ns() : st_gpu_ns + st_gpu_up_ns;
    const double dg = (double)(g - ts_gpu_last);
    ts_gpu_last = g;
    const double span = ts_last_ns > ts_first_ns ? (double)(ts_last_ns - ts_first_ns) : 0.0;
    ts_first_ns = ts_last_ns = 0;
    static int64_t waited_last = 0;   // ((Triforce, 11-23) the replay's waits for a recording slot: the GPU behind)
    // ((Triforce, 11-23) and every other host wait for the GPU, on all threads (gpu_wait_kinds.h: the game's fences and sync points,
    // a frame's fence; the compositor's image excluded, image_free). With the 3D at 1920 x 1080 on an RX 6700 XT the slot waits
    // stayed at 0.03 ms a frame while the host waited 6 to 17 ms a frame for the GPU elsewhere and submits blocked for up to 45
    // ms (11-23): the card was a limit the slot waits did not see, and Auto stayed at its top level)
    static ::gpu_wait_kinds::Reader host_waits;
    const double dw = (double)(st_wait_ns - waited_last) + (double)host_waits.take(nullptr, nullptr);
    waited_last = st_wait_ns;
    if (dg <= 0 || dg > 200e6 || span <= 0) return;   // (no GPU time read this present, or no frame of reports)
    const double k = 1.0 / 30.0;
    ts_ema_gpu_ns = ts_ema_gpu_ns ? ts_ema_gpu_ns + k * (dg - ts_ema_gpu_ns) : dg;
    ts_ema_span_ns = ts_ema_span_ns ? ts_ema_span_ns + k * (span - ts_ema_span_ns) : span;
    ts_ema_behind_ns += k * (std::max(0.0, dw) - ts_ema_behind_ns);
    // ((Triforce, 11-23) the card the frame's limit: the host waited for it, 2 ms a frame or more on average, until the waits fall
    // under 1 ms (two thresholds, so that the 3D is not stepped down and back up again around one). Not GPU-bound, the waits for
    // a frame's fence and the game's sync points come to 0.4 to 1.3 ms a frame (the same card at 854 x 480, 11-22))
    if (ts_ema_behind_ns >= 2e6) ts_gpu_limited = true;
    else if (ts_ema_behind_ns < 1e6) ts_gpu_limited = false;
    const bool gpu_limit = !ts_dyn_union() || ts_gpu_limited;
    ts_dyn_scale = std::clamp(ts_ema_gpu_ns / ts_ema_span_ns, 0.02, gpu_limit ? 8.0 : 1.0);
    static int64_t n = 0;
    if (++n % 1200 == 0)
        logf("vk: dynamic resolution's clock: the frame's GPU time %.2f ms (%s), the replay's span between its timestamp reports "
             "%.2f ms, the host's waits for the GPU %.2f ms: scale %.3f%s (RX_VK_DYNRES_GPU=0: 0.1)", ts_ema_gpu_ns / 1e6,
             ts_dyn_union() ? "the recordings' intervals as one union; RX_VK_DYNRES_UNION=0: their sum" : "the recordings' intervals summed",
             ts_ema_span_ns / 1e6, ts_ema_behind_ns / 1e6, ts_dyn_scale,
             ts_dyn_union() && !ts_gpu_limited ? ", at most 1: the card is not the frame's limit" : "");
}

/// A GPU-timeline write of guest memory (the stream's own writes: they reach memory in command order)
void gpu_write(VkCommandBuffer cmd, uint64_t gpu, const void* data, uint64_t n) {
    const uint8_t* d = (const uint8_t*)data;
    while (n) {   // (vkCmdUpdateBuffer: up to 64 KB, 4-byte aligned)
        const uint64_t k = std::min<uint64_t>(n, 65536);
        BufferRef b = gpu_buffer_bind(gpu, k, true);
        if (!b || (b.offset & 3) || (k & 3)) {   // (unaligned or outside the pools: on the CPU, as before)
            guest_cpu_write(gpu, d, k);
        } else {
            vkCmdUpdateBuffer(cmd, b.buffer, b.offset, k, d);
        }
        gpu += k, d += k, n -= k;
    }
}

// ---- (Triforce) RX_VK_EVENT_BARRIER (barrier_rules.h): the stream's event signals whose words wait for the next full barrier on
// their command buffer (vk_texture.cpp full_barrier records them right after it), in the order of the stream (a barrier of the
// transfers between each two: event_writes_record). Each word's buffer is bound at its
// signal, as the write was (memory_bind_event_write, gpu_buffer_bind: the page goes on the recording's write-backs then), so that
// recording them takes no lock: a full barrier may be recorded under the pools' lock ----
struct HeldWrite { uint64_t gpu; uint32_t v; VkBuffer buffer; VkDeviceSize offset; };
constexpr int kHeldWrites = 16;
thread_local HeldWrite held_writes[kHeldWrites];
thread_local int held_n = 0;
const HeldWrite* held_write(uint64_t gpu) {   // (the last held for that word)
    for (int i = held_n - 1; i >= 0; i--)
        if (held_writes[i].gpu == gpu) return &held_writes[i];
    return nullptr;
}
bool event_late_on() {
    static const bool on = [] {
        const char* e = getenv("RX_VK_EVENT_BARRIER");
        const bool every = getenv("RX_VK_BARRIER_EVERY_DRAW") != nullptr;
        const bool game = pass_barrier::game(getenv("RX_VK_PASS_BARRIER"), dev.props.vendorID, every);
        const bool v = barrier_rules::event_late(e, game);
        logf("vk: event signals: %s (RX_VK_EVENT_BARRIER%s%s; =full: a full barrier and the write at each signal, =late: on any card)",
             v ? "the word written right after the next full barrier on its command buffer, the pass going on"
               : "a full barrier and the word's write at each signal",
             e && *e ? "=" : !game ? ", the pass barriers' game mode off" : ", with the pass barriers' game mode", e && *e ? e : "");
        return v;
    }();
    return on;
}
} // namespace
void event_writes_record(VkCommandBuffer cmd) {
    if (!held_n) return;
    GprofSpan gp(cmd, "event signal (its write, after a full barrier)");
    gp.items = held_n;
    for (int i = 0; i < held_n; i++) {
        if (i) {   // (one after another, as the signals were: the game sees them done in their order)
            VkMemoryBarrier2 b{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
            b.srcStageMask = b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
            b.srcAccessMask = b.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
            VkDependencyInfo d{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
            d.memoryBarrierCount = 1, d.pMemoryBarriers = &b;
            vkCmdPipelineBarrier2(cmd, &d);
        }
        vkCmdUpdateBuffer(cmd, held_writes[i].buffer, held_writes[i].offset, 4, &held_writes[i].v);
    }
    held_n = 0;
}
namespace {

// ---- uniform updates (UPDATE_UB): written at the end of their recording; ub_overlay applies them to copies ----
struct UbUpdate {
    uint64_t value;   // the submission that writes it
    uint64_t dst;
    std::vector<uint8_t> bytes;
};
std::deque<UbUpdate> ub_updates;   // in stream order, oldest first
std::atomic<uint64_t> ub_list_epoch{1};   // (bumped when that deque gains or loses an update)
thread_local uint64_t ub_gen = 0;   // (each recording thread's: its draws' overlays change with what it passed)

// ---- parallel replay (RX_VK_PARALLEL=<threads>): MKW hands over nearly a frame's draws in one command buffer with
// its present, and waits for the last frame's GPU work before it submits the next: the replay of that command buffer
// (6-10 ms) was on the frame's critical path. A pass over its ops on the replay thread keeps only the state, and
// what has to happen in stream order (counter reports and the render conditions that read them, uniform updates);
// segments of it are then recorded on several threads from the state there, each into a command buffer of its own,
// submitted in order. ----
enum class Mode { Serial, Dry, Worker };
thread_local Mode rmode = Mode::Serial;
// ---- RX_VK_SEG_EARLY: segments handed out while the dry pass still runs (replay_handle_early). The dry pass appends to ub_updates
// and par_conds while the helpers read them (a deque's map and a vector's buffer may move as they grow). While ub_growing, the
// replay thread's appends hold ub_grow_mu exclusively and the helpers' reads (ub_overlay, ub_read, flush_ub_updates, a render
// condition) hold it shared; a helper reads only entries appended before its segment was handed out (its end was passed), the
// lock is for the containers. An append waiting for the lock holds back reads not begun yet (ub_grow_waiting): four or more
// helpers read the list at every draw, and a lock that lets new readers in while a writer waits kept an append waiting ----
std::shared_mutex ub_grow_mu;
std::atomic<bool> ub_growing{false};
std::atomic<bool> ub_grow_waiting{false};
thread_local int ub_read_depth = 0;   // (a read inside a read holds the lock once)
struct UbReadGuard {
    std::shared_lock<std::shared_mutex> lk;
    UbReadGuard() {
        if (ub_read_depth++ == 0 && rmode == Mode::Worker && ub_growing.load(std::memory_order_acquire)) {
            for (int spin = 0; ub_grow_waiting.load(std::memory_order_acquire); spin++)
                if (spin >= 64) std::this_thread::yield();
            lk = std::shared_lock<std::shared_mutex>(ub_grow_mu);
        }
    }
    ~UbReadGuard() { ub_read_depth--; }
    UbReadGuard(const UbReadGuard&) = delete;
    UbReadGuard& operator=(const UbReadGuard&) = delete;
};
struct UbGrowGuard {
    std::unique_lock<std::shared_mutex> lk;
    UbGrowGuard() {
        if (!ub_growing.load(std::memory_order_relaxed)) return;
        ub_grow_waiting.store(true, std::memory_order_release);
        lk = std::unique_lock<std::shared_mutex>(ub_grow_mu);
        ub_grow_waiting.store(false, std::memory_order_release);
    }
};
// (Triforce, RX_VK_OCC_QUERY: "occlusion queries" above) The samples-passed counting of the replay, one per NVN queue's state
// (replay_mu: whichever thread holds it replays the main stream), and of a parallel replay's segment, the recording thread's
// own (a helper thread's, or the replay thread's while it records a segment: rmode Worker)
std::unordered_map<const NvnState*, occ::Counter> occ_mains;
thread_local occ::Counter occ_seg;
occ::Counter& occ_ctr() {
    if (rmode == Mode::Worker) return occ_seg;
    static const NvnState* at = nullptr;   // (the last queue's, kept: its node does not move)
    static occ::Counter* c = nullptr;
    if (at != cur_state || !c) at = cur_state, c = &occ_mains[cur_state];
    return *c;
}
thread_local size_t ub_limit = SIZE_MAX;   // (a worker: the uniform updates before its place in the stream)
thread_local size_t cond_at = 0;           // (a worker: the next render condition's result)
std::vector<uint8_t> par_conds;            // (the render conditions' results, in stream order: the dry pass's)
// (RX_VK_SEG_EARLY) how many of par_conds are written, for the helpers' reads: the dry pass appends while early segments read, and a
// helper reads this count, never the vector's own size; par_conds_reset keeps room so an append never moves its buffer in play
std::atomic<size_t> par_conds_n{0};
constexpr size_t kCondRoom = 8192;
void par_conds_reset() {
    par_conds.clear();
    if (par_conds.capacity() < kCondRoom) par_conds.reserve(kCondRoom);
    par_conds_n.store(0, std::memory_order_release);
}
struct ParPoint {
    const uint8_t* p;
    NvnState s;
    size_t ub, cond;
    int64_t work;
};
std::vector<ParPoint> par_points;   // (every 64 draws and dispatches of the dry pass; RX_VK_PARALLEL_POINT below)
/// ((Triforce) RX_VK_PARALLEL_POINT=<n>, 8-256: a point every n draws and dispatches instead of 64. With early segments
/// (RX_VK_SEG_EARLY) a segment goes out once the dry pass passes the first point after its planned end: finer points hand it out
/// sooner. The early path copies only the points it takes; the old path copies every one (~27 KB each))
int64_t par_point_every() {
    static const int64_t v = getenv("RX_VK_PARALLEL_POINT") ? std::clamp<int64_t>(atoi(getenv("RX_VK_PARALLEL_POINT")), 8, 256) : 64;
    return v;
}
// (RX_VK_SEG_EARLY) the dry pass calls on_point at each point it keeps while replay_handle_early runs (the replay thread's only);
// wants says whether on_point would take the point at this work count and place (else its state is not copied)
struct SegEarlyHook {
    std::function<void(const ParPoint&)> on_point;
    std::function<bool(int64_t, const uint8_t*)> wants;
};
SegEarlyHook* seg_early_hook = nullptr;
// (Triforce) A temporal upscaler's or a frame generation's hooks in the draws, in stream order (stream_order.h): the dry pass
// tells them (dry_tail_find) up to the first draw or dispatch that takes what they noted (par_tail: the engine's point, or the
// upscale's dispatch); from there the command buffer is recorded in order, as one segment, after the others
bool dry_tail_find = false;
bool par_tail_at = false;
ParPoint par_tail;
thread_local bool hooks_told = false;   // (the segment being recorded on this thread: its draws' hooks told by the dry pass)
// (each draw's and dispatch's place in the stream: the command buffer's replay, the draws and dispatches before it in it)
uint64_t stream_cbs = 0;                // (the replay thread's: one more for each command buffer replayed)
thread_local uint64_t stream_cb = 0;
thread_local int64_t stream_work = 0;
// ((Triforce, 11-19) tex_warm.h: the draws and dispatches replayed since the last present, and those of the frame before it:
// a submission that follows a light frame makes and uploads the registered textures ahead, texture_warm_step)
std::atomic<int64_t> frame_work{0}, last_frame_work{0};
bool dry_clears_on() {   // (the dry pass marks a clear's targets too: NOP_CLEAR_COLOR in replay())
    static const bool v = getenv("RX_VK_NO_DRY_CLEARS") == nullptr;
    return v;
}
bool dry_copies_on() {   // (Triforce: and what copies and texture clears write: vk_xfer.cpp dry_copy_t2t. RX_VK_NO_DRY_COPIES=1: not)
    static const bool v = getenv("RX_VK_NO_DRY_COPIES") == nullptr;
    return v;
}
int64_t dry_work = 0;
// (Triforce, RX_VK_OCC_QUERY) A samples-passed report's place in the stream: the dry pass's (the command buffer it goes over,
// the draws and dispatches before it there) is what the segment's thread finds there too (record_segment: stream_cb, stream_work)
uint64_t occ_dry_cb = 0;
uint64_t occ_pos(bool dry) { return dry ? occ_dry_cb << 32 | (uint64_t)(dry_work & 0xffffffff) : replay_stream_pos(); }
size_t ub_first_of_recording = 0;  // (the current recording's first entry)
uint64_t rec_value_now = 0;

bool deferred_late() {   // (RX_VK_DEFERRED_LATE=1: deferred binds read from the game's arrays at the replay)
    static const bool v = getenv("RX_VK_DEFERRED_LATE") != nullptr;
    return v;
}

void ub_prune(uint64_t done) {
    if (ub_updates.empty() || ub_updates.front().value > done) return;
    while (!ub_updates.empty() && ub_updates.front().value <= done) {
        ub_updates.pop_front();
        if (ub_first_of_recording) ub_first_of_recording--;
    }
    ub_list_epoch.fetch_add(1, std::memory_order_relaxed);
}

} // namespace

/// (Evil Hookshot) the GPU's time in all recordings so far, ns (the timestamps read back so far): vk_memory.cpp's mirror trials
int64_t gpu_time_total_ns() { return st_gpu_ns; }
/// (Triforce) and with the upload command buffers' own time (the 120-present line's two): the performance overlay's GPU busy
/// per frame (vk_menu.cpp perf_sample; NX2navi's gpu_ms). 0 while the device has no timestamps
int64_t gpu_time_busy_ns() { return st_gpu_ns + st_gpu_up_ns; }

uint64_t ub_generation() {
    return ub_gen;
}
bool replay_hooks_told() { return hooks_told; }
uint64_t replay_stream_pos() { return stream_cb << 32 | (uint64_t)(stream_work & 0xffffffff); }
void ub_thread_off() {
    ub_limit = 0;
}
/// The open gap around [addr, addr+bytes) that no update covers. False when one does. [lo, hi) is that gap.
bool ub_gap(std::deque<UbUpdate>::const_iterator first, std::deque<UbUpdate>::const_iterator last,
            uint64_t addr, uint64_t bytes, uint64_t* lo, uint64_t* hi) {
    if (!bytes || addr + bytes < addr) return false;
    uint64_t left = 0, right = ~uint64_t{0};
    const uint64_t stop = addr + bytes;
    for (auto it = first; it != last; ++it) {
        const uint64_t start = it->dst, end = start + it->bytes.size();
        if (start < stop && addr < end) return false;
        if (end <= addr && end > left) left = end;
        if (start >= stop && start < right) right = start;
    }
    *lo = left;
    *hi = right;
    return true;
}
struct UbGapCache {
    uint64_t epoch = 0, lo = 0, hi = 0;
    size_t first = 0, lim = 0;
    bool on = false;
};
// ((Triforce) RX_VK_UB_GAP8, on unless 0) the gaps kept: 8 a thread, not 1. A draw's uniform buffers alternate (a stage's
// own and the frame's, a few a draw), and one gap kept was replaced at each of them, so the next draw's look at the other
// found it gone and walked the updates again (measured elsewhere with the per-stage descriptor work beside it: Kokiri Forest,
// full descriptor builds a draw 0.92 -> 0.66). Each gap kept holds for its list epoch and its [first, lim) of the updates,
// as the one did: the same answers, found more often. =0: one, as before
bool ub_gap8_on() {
    static const bool on = !(getenv("RX_VK_UB_GAP8") && atoi(getenv("RX_VK_UB_GAP8")) == 0);
    return on;
}
thread_local UbGapCache ub_gap_cache[8];
thread_local uint64_t ub_gap_epoch = 0;
thread_local size_t ub_gap_count = 0, ub_gap_next = 0;
bool ub_gap_holds(uint64_t addr, uint64_t n, size_t first, size_t lim) {
    UbReadGuard ub_guard;   // (RX_VK_SEG_EARLY)
    if (!n || addr + n < addr) return false;
    const uint64_t epoch = ub_list_epoch.load(std::memory_order_relaxed);
    if (!ub_gap8_on()) {
        const UbGapCache& c = ub_gap_cache[0];
        return c.on && c.epoch == epoch && c.first == first && c.lim == lim && addr >= c.lo && addr + n <= c.hi;
    }
    if (ub_gap_epoch != epoch) return false;
    const uint64_t end = addr + n;
    for (size_t i = 0; i < ub_gap_count; i++) {
        const UbGapCache& c = ub_gap_cache[i];
        if (c.on && c.epoch == epoch && c.first == first && c.lim == lim && addr >= c.lo && end <= c.hi) return true;
    }
    return false;
}
bool ub_try_gap(size_t first, size_t lim, uint64_t addr, uint64_t n) {
    UbReadGuard ub_guard;   // (RX_VK_SEG_EARLY)
    if (first > lim) return false;
    const uint64_t epoch = ub_list_epoch.load(std::memory_order_relaxed);
    // (a background thread's range is empty: it reads nothing of the deque, not even its start, while the replay
    // thread changes it)
    using It = std::deque<UbUpdate>::const_iterator;
    const It from = first == lim ? It{} : ub_updates.cbegin() + first, to = first == lim ? It{} : from + (lim - first);
    uint64_t lo = 0, hi = 0;
    if (!ub_gap(from, to, addr, n, &lo, &hi)) return false;
    if (ub_list_epoch.load(std::memory_order_relaxed) != epoch) return false;   // (the list changed: do not keep the gap)
    if (!ub_gap8_on()) {
        ub_gap_cache[0] = {epoch, lo, hi, first, lim, true};
        return true;
    }
    if (ub_gap_epoch != epoch) {   // ((Triforce, RX_VK_UB_GAP8) a new epoch: the gaps of the last are gone)
        ub_gap_epoch = epoch;
        ub_gap_count = 0;
        ub_gap_next = 0;
    }
    for (size_t i = 0; i < ub_gap_count; i++) {
        UbGapCache& c = ub_gap_cache[i];
        if (c.first == first && c.lim == lim && c.lo == lo && c.hi == hi) {
            c.epoch = epoch, c.on = true;
            return true;
        }
    }
    size_t slot;
    if (ub_gap_count < 8) {
        slot = ub_gap_count++;
    } else {
        slot = ub_gap_next;
        ub_gap_next = (ub_gap_next + 1) & 7;
    }
    ub_gap_cache[slot] = {epoch, lo, hi, first, lim, true};
    return true;
}
// (a draw reads the same uniform words as the draw before it. The gap is what says later updates missed the word:
// it is kept while that gap covers it and its page is unstamped)
struct UbWord {
    uint64_t addr = 0, rec = 0;
    WriteGen page;   // (its page's write generation then, 64 bits: write_gen.h)
    uint32_t v = 0;
    bool on = false;
};
thread_local UbWord ub_words[128];
uint32_t ub_word_index(uint64_t addr) {
    // Words 512 bytes or a page apart share the low seven word bits. Add higher bits to separate those strides
    // while keeping runs of up to 64 words collision-free. Hits still compare the full address in ub_word_hit.
    static const bool linear = getenv("RX_VK_UB_WORD_HASH") && atoi(getenv("RX_VK_UB_WORD_HASH")) == 0;
    const uint64_t word = addr >> 2;
    return (uint32_t)((linear ? word : word + (word >> 7) + (word >> 14)) & 127);
}
bool ub_word_hit(uint64_t addr, size_t lim, uint32_t* out) {
    UbReadGuard ub_guard;   // (RX_VK_SEG_EARLY)
    UbWord& w = ub_words[ub_word_index(addr)];
    if (!w.on || w.addr != addr || w.rec != rec_value_now || w.page != memory_page_stamp(addr)) return false;
    if (!ub_gap_holds(addr, 4, 0, lim)) return false;
    *out = w.v;
    return true;
}
// (a range an update does overlap: the stream copy stays while the gap's update list is unchanged and the copy is
// still in the recording's stream. A range in the gap has no copy)
struct UbCopy {
    const uint8_t* base = nullptr;
    uint64_t addr = 0, n = 0, at = 0, rec = 0, view = 0, epoch = 0;
    size_t lim = 0, first = 0;
    bool on = false;
};
thread_local UbCopy ub_copies[8];
bool ub_copy_hit(uint64_t addr, uint64_t n, const uint8_t* base, size_t first, size_t lim, uint64_t* at) {
    UbReadGuard ub_guard;   // (RX_VK_SEG_EARLY)
    UbCopy& c = ub_copies[((addr >> 4) ^ n) & 7];
    if (!c.on || c.base != base || c.addr != addr || c.n != n || c.first != first || c.lim != lim ||
        c.rec != rec_value_now || c.epoch != ub_list_epoch.load(std::memory_order_relaxed) ||
        c.view != memory_capture_view())
        return false;
    if (!stream_holds(base, c.at, n)) return false;
    *at = c.at;
    return true;
}
void ub_copy_keep(uint64_t addr, uint64_t n, const uint8_t* base, size_t first, size_t lim, uint64_t at,
                  uint64_t view, uint64_t epoch) {
    if (view != memory_capture_view()) return;
    if (epoch != ub_list_epoch.load(std::memory_order_relaxed)) return;
    UbCopy& c = ub_copies[((addr >> 4) ^ n) & 7];
    c = {};
    c.on = true, c.base = base, c.addr = addr, c.n = n, c.at = at, c.first = first, c.lim = lim;
    c.rec = rec_value_now, c.view = view, c.epoch = epoch;
}
// ((Triforce, 11-22, the performance audit's DESC-06, after Source A's) alloc(n, align): the caller's allocator as a plain
// function with the alignment it wants (vk_draw.cpp's stream_alloc). It was a std::function, made of a capturing lambda at
// every uniform buffer of every draw)
uint64_t ub_overlay(uint64_t addr, uint64_t n, uint8_t* base, uint64_t (*alloc)(uint64_t, uint64_t), uint64_t align) {
    UbReadGuard ub_guard;   // (RX_VK_SEG_EARLY)
    // (a worker: those before its place in the stream; a background thread: none, not even the list's size)
    const size_t lim = ub_limit ? std::min(ub_limit, ub_updates.size()) : 0;
    static const bool cur_only = getenv("RX_VK_UB_CUR_ONLY") != nullptr;   // (A/B: this submission's updates only)
    const size_t first = cur_only ? std::min(ub_first_of_recording, lim) : 0;
    // ((Triforce) no update to look at: nothing over the range, the answer the walks below give for an empty list. A copy is
    // kept only where an update overlapped (ub_copy_keep), and the gap of an empty list is the whole range: not looked for)
    if (first == lim) return UINT64_MAX;
    if (ub_gap_holds(addr, n, first, lim)) return UINT64_MAX;
    const uint64_t view = memory_capture_view();
    uint64_t kept = 0;
    if (ub_copy_hit(addr, n, base, first, lim, &kept)) return kept;
    if (ub_try_gap(first, lim, addr, n)) return UINT64_MAX;
    const uint64_t epoch = ub_list_epoch.load(std::memory_order_relaxed);
    bool any = false;
    for (size_t i = first; i < lim; i++) {
        const UbUpdate& u = ub_updates[i];
        if (u.dst < addr + n && addr < u.dst + u.bytes.size()) {
            any = true;
            break;
        }
    }
    if (!any) return UINT64_MAX;
    const uint64_t at = alloc(n, align);
    if (at == UINT64_MAX) return UINT64_MAX;
    uint8_t* p = base + at;
    if (!memory_read_as_submitted(addr, p, n)) std::memset(p, 0, n);
    for (size_t i = first; i < lim; i++) {
        const UbUpdate& u = ub_updates[i];
        const uint64_t lo = std::max(addr, u.dst), hi = std::min(addr + n, u.dst + u.bytes.size());
        if (lo < hi) std::memcpy(p + (lo - addr), u.bytes.data() + (lo - u.dst), hi - lo);
    }
    st_ub_overlays++;
    ub_copy_keep(addr, n, base, first, lim, at, view, epoch);
    return at;
}

/// Guest memory as the stream's place sees it: as it was at the submission (the capture), with the uniform updates
/// the stream made before this place (a worker: before its segment) over it. For what the replay reads on the CPU for
/// the GPU's sake (handles in uniform and storage buffers): the game's memory now may be its next frames'.
bool ub_read(uint64_t addr, void* dst, uint64_t n) {
    UbReadGuard ub_guard;   // (RX_VK_SEG_EARLY)
    const size_t lim = ub_limit ? std::min(ub_limit, ub_updates.size()) : 0;
    if (n == 4) {
        uint32_t v = 0;
        if (ub_word_hit(addr, lim, &v)) {
            std::memcpy(dst, &v, 4);
            return true;
        }
    }
    const WriteGen page = n == 4 ? memory_page_stamp(addr) : WriteGen{};
    if (!memory_read_as_submitted(addr, dst, n)) return false;
    // (most words are not inside an inline update: the scan that finds that is kept for the gap, and the next words
    // in the gap do not walk the list. A word kept from that gap is the capture's own bytes)
    if (ub_gap_holds(addr, n, 0, lim) || ub_try_gap(0, lim, addr, n)) {
        if (n == 4 && page == memory_page_stamp(addr)) {
            UbWord& w = ub_words[ub_word_index(addr)];
            uint32_t v = 0;
            std::memcpy(&v, dst, 4);
            w = {};
            w.on = true, w.addr = addr, w.v = v, w.rec = rec_value_now, w.page = page;
        }
        return true;
    }
    for (size_t i = 0; i < lim; i++) {
        const UbUpdate& u = ub_updates[i];
        const uint64_t lo = std::max(addr, u.dst), hi = std::min(addr + n, u.dst + u.bytes.size());
        if (lo < hi) std::memcpy((uint8_t*)dst + (lo - addr), u.bytes.data() + (lo - u.dst), hi - lo);
    }
    return true;
}

namespace {

/// The recording's uniform updates into guest memory (after its draws: the ones that came after an update read
/// their overlay copies). ((Triforce) lim: those before that entry only, the early tail's cut in a parallel replay's recording
/// after its segments, whose dry pass listed the tail's updates already: tail_begin)
// ((Triforce, 11-22, the performance audit's SYNC-21, after Source A's; RX_VK_UB_BATCH: unset or 0 as before, 1 the batch,
// 2 as before with the overlaps counted; off until it is measured) ub_batch.h says what the batch is. The counts, for the
// line every 600 flushes that wrote any update with the switch at 1 or 2 or in the lab knob's phases: the updates, the
// runs ended by an overlap and by another destination buffer, the copies and their regions, the pieces written the old
// way because the stream was full, and the pieces outside the pools (on the CPU, as before)
int ub_batch_mode() {
    static const int mode = [] {
        const char* e = getenv("RX_VK_UB_BATCH");
        const int v = e && *e ? atoi(e) : 0;
        if (v == 1) logf("vk: a recording's uniform updates as copies of many regions from its stream, a barrier where they overlap (RX_VK_UB_BATCH=1)");
        if (v == 2) logf("vk: a recording's uniform updates as before, their overlaps counted (RX_VK_UB_BATCH=2)");
        return v == 1 || v == 2 ? v : 0;
    }();
    return mode;
}
std::atomic<int64_t> st_ubb_flushes{0}, st_ubb_updates{0}, st_ubb_overlaps{0}, st_ubb_imports{0}, st_ubb_copies{0}, st_ubb_regions{0},
    st_ubb_fallbacks{0}, st_ubb_cpu{0};
void ub_batch_line(bool batched) {
    if (st_ubb_flushes.fetch_add(1, std::memory_order_relaxed) % 600 != 599) return;
    logf("vk: uniform updates (600 flushes, %s): %lld updates; %lld times one wrote bytes an earlier one of its run had written%s, "
         "%lld times the destination buffer changed; %lld copies of %lld regions, %lld pieces written singly (the stream full), "
         "%lld on the CPU (outside the pools) (RX_VK_UB_BATCH)", batched ? "batched" : "as before, counted",
         (long long)st_ubb_updates.exchange(0), (long long)st_ubb_overlaps.exchange(0), batched ? " (a barrier each)" : "",
         (long long)st_ubb_imports.exchange(0), (long long)st_ubb_copies.exchange(0), (long long)st_ubb_regions.exchange(0),
         (long long)st_ubb_fallbacks.exchange(0), (long long)st_ubb_cpu.exchange(0));
}
/// The updates [first, end) batched (RX_VK_UB_BATCH=1): between the flush's two barriers, the same pieces gpu_write makes
/// and the same binding of each, in stream order. A piece's bytes go into the recording's stream and its place into the
/// run's copy; a run ends as ub_batch.h says. A piece outside the pools is written on the CPU, as before; a piece that is
/// not 4-byte aligned is a region like any other (a copy has no such rule), no longer a CPU write at record time. With the
/// stream full, what is batched is copied and the piece is written as gpu_write writes it
void flush_ub_batched(VkCommandBuffer cmd, size_t first, size_t end, GprofSpan& gp) {
    static thread_local ub_batch::Run<VkBuffer> run;
    static thread_local std::vector<VkBufferCopy> regions;
    run.clear(), regions.clear();
    int64_t overlaps = 0, imports = 0, copies = 0, copied = 0, fallbacks = 0, on_cpu = 0;
    const auto copy = [&] {   // (the regions so far, as one copy)
        if (!regions.empty()) {
            vkCmdCopyBuffer(cmd, run.src, run.dst, (uint32_t)regions.size(), regions.data());
            copies++, copied += (int64_t)regions.size();
        }
        regions.clear(), run.copied();
    };
    for (size_t i = first; i < end; i++) {
        const UbUpdate& u = ub_updates[i];
        gp.bytes += u.bytes.size();
        uint64_t gpu = u.dst, n = u.bytes.size();
        const uint8_t* d = u.bytes.data();
        while (n) {
            const uint64_t k = std::min<uint64_t>(n, 65536);
            const BufferRef b = gpu_buffer_bind(gpu, k, true);
            if (!b) {
                guest_cpu_write(gpu, d, k), on_cpu++;
            } else {
                const BufferRef s = stream_copy(d, k);
                const ub_batch::Before what = run.before(s.buffer, b.buffer, b.offset, b.offset + k);
                if (what == ub_batch::RUN_OVERLAP || what == ub_batch::RUN_IMPORT) {
                    copy();
                    full_barrier(cmd);   // (the next run's writes come after this one's: the same bytes, or the same memory through another buffer)
                    (what == ub_batch::RUN_OVERLAP ? overlaps : imports)++;
                    run.begin(b.buffer);
                } else if (what == ub_batch::COPY || !s) {
                    copy();   // (the bytes are in another stream buffer, or this piece is written singly below: what is batched goes first)
                }
                if (!run.any) run.begin(b.buffer);
                if (s) {
                    regions.push_back({s.offset, b.offset, k});
                    run.add(s.buffer, b.offset, b.offset + k);
                } else {   // (no room in the stream: as gpu_write writes it)
                    fallbacks++;
                    if ((b.offset & 3) || (k & 3)) guest_cpu_write(gpu, d, k);
                    else vkCmdUpdateBuffer(cmd, b.buffer, b.offset, k, d), run.wrote(b.offset, b.offset + k);
                }
            }
            gpu += k, d += k, n -= k;
        }
    }
    copy();
    st_ubb_updates.fetch_add((int64_t)(end - first), std::memory_order_relaxed);
    st_ubb_overlaps.fetch_add(overlaps, std::memory_order_relaxed), st_ubb_imports.fetch_add(imports, std::memory_order_relaxed);
    st_ubb_copies.fetch_add(copies, std::memory_order_relaxed), st_ubb_regions.fetch_add(copied, std::memory_order_relaxed);
    st_ubb_fallbacks.fetch_add(fallbacks, std::memory_order_relaxed), st_ubb_cpu.fetch_add(on_cpu, std::memory_order_relaxed);
}
void flush_ub_updates(VkCommandBuffer cmd, size_t lim = SIZE_MAX) {
    UbReadGuard ub_guard;   // (RX_VK_SEG_EARLY)
    const size_t end = std::min(lim, ub_updates.size());
    if (ub_first_of_recording >= end) return;
    GprofSpan gp(cmd, "ubupd (the stream's uniform updates -> guest memory, with its barriers)");
    gp.items = (int)(end - ub_first_of_recording);
    // ((Triforce, 11-22, SYNC-21) the batch with the switch at 1, or in the lab knob ubbatch's phases)
    const int mode = ub_batch_mode();
    const bool batched = mode == 1 || lab_ab::on("ubbatch");
    full_barrier(cmd);
    if (batched) {
        flush_ub_batched(cmd, ub_first_of_recording, end, gp);
    } else {
        if (mode == 2) {   // (counted by guest address: what a batch's runs would end at, the destination buffers not known here)
            static thread_local ub_batch::Run<uint64_t> seen;
            seen.clear(), seen.begin(0);
            int64_t overlaps = 0;
            for (size_t i = ub_first_of_recording; i < end; i++) {
                const uint64_t at = ub_updates[i].dst, to = at + ub_updates[i].bytes.size();
                if (seen.before(0, 0, at, to) == ub_batch::RUN_OVERLAP) overlaps++, seen.begin(0);
                seen.add(0, at, to);
            }
            st_ubb_updates.fetch_add((int64_t)(end - ub_first_of_recording), std::memory_order_relaxed);
            st_ubb_overlaps.fetch_add(overlaps, std::memory_order_relaxed);
        }
        for (size_t i = ub_first_of_recording; i < end; i++)
            gpu_write(cmd, ub_updates[i].dst, ub_updates[i].bytes.data(), ub_updates[i].bytes.size()), gp.bytes += ub_updates[i].bytes.size();
    }
    full_barrier(cmd);
    if (batched || mode == 2) ub_batch_line(batched);
}

/// (mesh shading: the stages its resources are bound to, beyond NVN's six)
void log_stage_bind(uint32_t op, int stage) {
    static int logged[64];
    if (stage >= 0 && stage < 64 && logged[stage]++ < 3) logf("vk: record %u binds to stage %d", op, stage);
}

void maybe_split(VkCommandBuffer& cmd);
// ((Triforce, 11-22, the performance audit's REPLAY-14, after Source A's) Intel's two workarounds at a submission's splits,
// barrier_rules.h, each read once and both logged in one line: a part ends only right before a plain draw
// (RX_VK_SPLIT_BEFORE_DRAW), and a part's end writes no uniform updates where there are no mirrors (RX_VK_SPLIT_UBFLUSH).
// Off and on in that order on every other vendor's GPU, which is the replay as it was
extern bool part_end_wanted, part_end_now;
bool dry_point_wanted = false;   // (the dry pass's count asked for a point and the rule holds it for the next plain draw)
bool split_rules(int which) {
    static const bool before_draw = barrier_rules::split_before_draw(getenv("RX_VK_SPLIT_BEFORE_DRAW"), dev.props.vendorID);
    static const bool ub_flush = [] {
        const bool flush = barrier_rules::split_ub_flush(getenv("RX_VK_SPLIT_UBFLUSH"), dev.props.vendorID, pools_mirrored());
        logf("vk: a submission's parts: ended only right before a plain draw %s, uniform updates written at each part's end %s "
             "(RX_VK_SPLIT_BEFORE_DRAW, RX_VK_SPLIT_UBFLUSH: 0 or 1; Intel's drivers by default)",
             before_draw ? "on" : "off", flush ? "on" : "off");
        return flush;
    }();
    return which ? ub_flush : before_draw;
}
inline bool split_before_draw_on() { return split_rules(0); }
inline bool split_ub_flush_on() { return split_rules(1); }
// ((Triforce) the early tail, below maybe_split: RX_VK_TAIL_EARLY, tail_early.h)
bool tail_on();
bool tail_last(uint64_t gpu, uint32_t* v);
bool tail_hold(VkCommandBuffer cmd, uint64_t gpu, uint32_t v);
void tail_at_dispatch(VkCommandBuffer& cmd, NvnState& s);
// (the gameplay upscale's dispatch, as the parallel replay's dry pass finds it with the early tail on: par_up, the state before it.
// The segments end there and the rest of the command buffer is recorded after them on the replay thread, where the tail begins)
bool dry_up_find = false, par_up_at = false;
ParPoint par_up;
void dry_up_check(const uint8_t* p, const nvn_op_hdr& h, NvnState& s) {
    if ((h.op != NOP_DISPATCH && h.op != NOP_DISPATCH_INDIRECT) || !s.render_enabled || !upscale_dispatch(s)) return;
    dry_up_find = false, par_up_at = true;
    par_up.p = p, par_up.s = s, par_up.ub = ub_updates.size(), par_up.cond = par_conds.size(), par_up.work = dry_work;
}

/// The handles already stored, so a rebind of the same ones does not rebuild descriptors
bool handles_unchanged(const uint64_t* have, const uint64_t* next, int n) {
    if (n < 0) return false;
    for (int i = 0; i < n; i++)
        if (have[i] != next[i]) return false;
    return true;
}
/// A uniform or storage binding already stored
bool buf_unchanged(int32_t stage, int32_t index, uint64_t addr, uint64_t size, int32_t nstage, int32_t nindex,
                   uint64_t naddr, uint64_t nsize) {
    return stage == nstage && index == nindex && addr == naddr && size == nsize;
}

/// (Triforce) The dry pass, at each draw and dispatch while dry_tail_find: told to the temporal hooks as replay() would
/// draw or dispatch it (vk_draw.cpp dry_temporal_draw, dry_temporal_dispatch); at the first that takes what they noted, the
/// state before it is kept as par_tail and the telling ends
void dry_tail_check(const uint8_t* p, const nvn_op_hdr& h, const uint8_t* a, uint32_t avail, NvnState& s) {
    const bool drawn = s.render_enabled && !s.raster_discard;
    bool at = false;
    switch (h.op) {
    case NOP_DRAW: at = drawn && dry_temporal_draw(s, payload<nvn_p_draw>(a, avail).prim, false); break;
    case NOP_DRAW_IDX: at = drawn && dry_temporal_draw(s, payload<nvn_p_draw_idx>(a, avail).prim, false); break;
    case NOP_DRAW_INDIRECT: at = drawn && dry_temporal_draw(s, payload<nvn_p_draw_indirect>(a, avail).prim, false); break;
    case NOP_DRAW_MESH: at = drawn && dry_temporal_draw(s, 0, true); break;
    case NOP_DISPATCH: case NOP_DISPATCH_INDIRECT: at = s.render_enabled && dry_temporal_dispatch(s); break;
    default: return;
    }
    if (!at) return;
    dry_tail_find = false, par_tail_at = true;
    par_tail.p = p, par_tail.s = s, par_tail.ub = ub_updates.size(), par_tail.cond = par_conds.size(), par_tail.work = dry_work;
}

// ---- (Triforce) RX_VK_MESH_AHEAD (mesh_ahead.h): a run of indirect mesh draws, their records copied at the first of them ----
/// What an op is to a run (NX2navi's op_linear): 0 it ends the run (it records outside a pass, writes memory on the GPU's timeline,
/// changes the targets, orders the queues, or ends the stream), 1 it may be in one (state, draws, what reaches only the CPU: the
/// counter reports the replay writes as it records, the render conditions it reads), 2 an indirect mesh draw
int mesh_run_kind(uint32_t op, const uint8_t* rec) {
    switch (op) {
    case NOP_BEGIN: case NOP_JUMP: case NOP_CALL: case NOP_VIEWPORTS: case NOP_SCISSOR: case NOP_DEPTH_RANGE: case NOP_STENCIL:
    case NOP_POLY_OFFSET: case NOP_BLEND_COLOR: case NOP_DEPTH_CLAMP: case NOP_RASTER_DISCARD: case NOP_PRIMITIVE_RESTART:
    case NOP_COPY_STRIDE: case NOP_SET_TEX_POOL: case NOP_SET_SAMP_POOL: case NOP_DRAW: case NOP_DRAW_IDX: case NOP_DRAW_INDIRECT:
    case NOP_BIND_PROGRAM: case NOP_BIND_STATE: case NOP_BIND_VATTR: case NOP_BIND_VSTREAM: case NOP_BIND_VBUF: case NOP_BIND_UBO:
    case NOP_BIND_SSBO: case NOP_BIND_TEX: case NOP_BIND_SAMP: case NOP_BIND_IMG: case NOP_BIND_BUFS: case NOP_PUSH_CONST:
    case NOP_UI_TAG:
    case NOP_REPORT_COUNTER: case NOP_RESET_COUNTER: case NOP_RENDER_ENABLE: case NOP_RENDER_COND:
        return 1;
    case NOP_DRAW_MESH: {
        nvn_op_hdr h;
        std::memcpy(&h, rec, sizeof h);
        return payload<nvn_p_draw_mesh>(rec + 8, h.size - 8).indirect ? 2 : 1;
    }
    default: return 0;
    }
}
/// The indirect mesh draw at p is about to be drawn: its op, and the draws after it in its run (up to end) unless their records were
/// copied already, for vk_draw.cpp's conversion (mesh_indirect_convert)
void mesh_ahead_note(const uint8_t* p, const uint8_t* end) {
    mesh_ahead::Pending& m = mesh_ahead::t_pending;
    m.op = p, m.n = 0;
    if (!mesh_ahead_enabled() || mesh_ahead::t_table.holds(p)) return;
    const uint8_t* run[mesh_ahead::kMax];
    const int k = mesh_ahead::scan(p, end, run, mesh_ahead::kMax, mesh_run_kind);
    for (int i = 0; i < k; i++) {
        nvn_op_hdr h;
        std::memcpy(&h, run[i], sizeof h);
        const auto d = payload<nvn_p_draw_mesh>(run[i] + 8, h.size - 8);
        m.next[m.n++] = {run[i], d.indirect, d.max, d.stride};
    }
}

// ((Triforce VR) a command buffer walked again for the other eye: what it would do to the game's memory and synchronisation
// a second time is left out (event signals and waits, counters, the early tail)
bool second_eye = false;
/// ((Triforce) RX_VK_FALLBACK_OVERLAP, fallback_overlap.h) The ops a batch of the mesh fallback's draws goes on through: state that
/// each waiting draw has a copy of (vk_draw.cpp fallback_batch), and another mesh draw the batch has room for. Every other op
/// draws the batch first (render targets, pools, uniform updates, draws, dispatches, copies, barriers, events, the stream's
/// end): what it does or changes comes after the waiting draws, as in the stream. A counter's reset or report goes on too while
/// its bookkeeping is the CPU's alone, in stream order (the replay writes the report as it passes it); with the occlusion
/// queries on (occ_live, RX_VK_OCC_QUERY) the reset and the report record the queries' ends and resets into the command buffer,
/// and the waiting draws are counted by the queries before them: the batch is drawn first. A render condition is read on the
/// CPU, its answer in each draw's state
bool fallback_batch_goes_on(uint32_t op, const uint8_t* a, uint32_t avail) {
    static constexpr uint32_t kState[] = {
        NOP_BEGIN, NOP_JUMP, NOP_CALL, NOP_UI_TAG, NOP_VIEWPORTS, NOP_SCISSOR, NOP_DEPTH_RANGE, NOP_BIND_PROGRAM, NOP_BIND_STATE,
        NOP_BIND_VATTR, NOP_BIND_VSTREAM, NOP_BIND_VBUF, NOP_BIND_BUFS, NOP_BIND_UBO, NOP_BIND_SSBO, NOP_BIND_TEX, NOP_BIND_SAMP,
        NOP_BIND_IMG, NOP_STENCIL, NOP_POLY_OFFSET, NOP_BLEND_COLOR, NOP_PRIMITIVE_RESTART, NOP_DEPTH_CLAMP, NOP_RASTER_DISCARD,
        NOP_RENDER_ENABLE, NOP_COPY_STRIDE, NOP_PUSH_CONST, NOP_RENDER_COND};
    for (const uint32_t k : kState)
        if (op == k) return true;
    if (op == NOP_RESET_COUNTER || op == NOP_REPORT_COUNTER) return !occ_live;
    if (op != NOP_DRAW_MESH) return false;
    const auto d = payload<nvn_p_draw_mesh>(a, avail);   // (an indirect one never: its records' count is the GPU's)
    return fallback_batch_room(d.indirect || d.count_addr);
}
// (replay()'s two calls, the batch's branches kept out of it: the renderer's play profile matches a function by a hash of its
// control flow (if, ?:, !, &&, ||), and a call added keeps it. A GPU that never batches the fallback's draws, mesh shaders' or a
// mixed one's, asks nothing more an op)
/// At the walk's end: a batch waiting is drawn, never past the stream's end
void fallback_batch_end(VkCommandBuffer cmd) {
    static const bool batches = fallback_batch_able();
    if (batches && fallback_batch_pending()) fallback_batch_flush(cmd);
}
/// Before an op: a batch waiting is drawn first unless the op goes on through it (fallback_batch_goes_on)
void fallback_batch_before(VkCommandBuffer cmd, const nvn_op_hdr& h, const uint8_t* p) {
    static const bool batches = fallback_batch_able();
    if (batches && fallback_batch_pending() && (h.size < 8 || !fallback_batch_goes_on(h.op, p + 8, h.size - 8)))
        fallback_batch_flush(cmd);
}

void replay(VkCommandBuffer& cmd, NvnState& s, const uint8_t* p, const uint8_t* end = nullptr) {
    const Mode mode = rmode;
    const bool dry = mode == Mode::Dry, worker = mode == Mode::Worker;
    mesh_ahead::t_table.clear();   // ((Triforce) RX_VK_MESH_AHEAD: what was copied ahead holds within one walk of a command buffer)
    const uint8_t* const cb_start = p;
    const bool span_probe = xr_span_wanted();
    for (;;) {
        if (p == end) {
            fallback_batch_end(cmd);   // ((Triforce) RX_VK_FALLBACK_OVERLAP: the mesh fallback's draws waiting in a batch)
            return;
        }
        nvn_op_hdr h;
        std::memcpy(&h, p, sizeof h);
        fallback_batch_before(cmd, h, p);   // ((Triforce) RX_VK_FALLBACK_OVERLAP: drawn first unless this op goes on through them)
        if (h.size < 8) {   // (Triforce-dev, diagnostics: an op that cannot be one: the stream was freed or written over)
            static int logged;
            if (logged++ < 20)
                logf("vk: replay: op %u of size %u at %p (recording value %llu, %s): the rest of this command buffer is left out",
                     (unsigned)h.op, (unsigned)h.size, (const void*)p, (unsigned long long)rec_value_now,
                     dry ? "dry" : worker ? "worker" : "serial");
            return;
        }
        const uint8_t* a = p + 8;
        const uint32_t avail = h.size - 8;
        if (!dry && span_probe) xr_span_probe(h.op, a, avail, cb_start, rec_value_now, s);   // ((Triforce VR) RX_VK_XR_SPAN
        // ((Triforce, 11-22, the performance audit's REPLAY-14, after Source A's) A part, or a helper thread's segment, that
        // was due to end waits for the next plain draw and ends right before it (barrier_rules.h split_before_draw: Intel's
        // GPUs, whose driver draws the plain draws of a command buffer that begins with mesh draws as shards). Both flags are
        // only ever set with the rule on: nothing here runs on another vendor's GPU
        if (!worker && (part_end_wanted || dry_point_wanted) &&
            barrier_rules::cut_ok(h.op == NOP_DRAW || h.op == NOP_DRAW_IDX || h.op == NOP_DRAW_INDIRECT, s.render_enabled, s.raster_discard)) {
            if (dry && dry_point_wanted) {
                dry_point_wanted = false;   // (the point the count asked for: here, with the state before this draw)
                if (!seg_early_hook || seg_early_hook->wants(dry_work, p)) {
                    par_points.push_back({p, s, ub_updates.size(), par_conds.size(), dry_work});
                    if (seg_early_hook) seg_early_hook->on_point(par_points.back());
                }
            } else if (!dry && part_end_wanted) {
                part_end_now = true;
                maybe_split(cmd);
                part_end_now = false;
            }
        }
        if (dry && dry_tail_find) dry_tail_check(p, h, a, avail, s);
        if (dry && dry_up_find) dry_up_check(p, h, s);   // ((Triforce) the early tail: par_up)
        if (mesh_ahead::t_table.n && !mesh_run_kind(h.op, p)) mesh_ahead::t_table.clear();   // ((Triforce) the run ends here)
        switch (h.op) {
        case NOP_END: return;
        case NOP_BEGIN: s.ui_tag = 0; break;   // ((Triforce) world-space UI: a recording starts untagged, as the recorder assumes)
        case NOP_JUMP: case NOP_CALL: break;
        case NOP_UI_TAG: s.ui_tag = payload<nvn_p_ui_tag>(a, avail).tag ? 1 : 0; break;   // ((Triforce) the next draws are a world-space UI's, host/hos_ui_tag.h)
        // ---- memory the stream writes: on the GPU timeline ----
        case NOP_SIGNAL_EVENT: {
            if (second_eye) break;
            if (!worker) {   // (in stream order: the replay thread's pass)
                const auto e = payload<nvn_p_signal>(a, avail);
                memory_note_event_word(e.gpu);   // ((Triforce, 11-26) RX_VK_LATE_EVENTS: the pages that hold GPU-signalled event words)
                ev_cpu_apply();
                auto it = ev_values.find(e.gpu);
                uint32_t old = it != ev_values.end() ? it->second : 0;
                if (it == ev_values.end()) host->gpu_read(e.gpu, &old, 4);
                ev_values[e.gpu] = e.mode == NVN_EVENT_SIGNAL_MODE_ADD ? old + e.value : e.value;
            }
            if (dry) break;
            const auto e = payload<nvn_p_signal>(a, avail);
            uint32_t v = e.value;
            const HeldWrite* held = held_n ? held_write(e.gpu) : nullptr;   // ((Triforce) RX_VK_EVENT_BARRIER: its word not written yet)
            if (e.mode == NVN_EVENT_SIGNAL_MODE_ADD) {   // (the add on the CPU's view: events are few and in order)
                uint32_t old = 0;
                if (held) old = held->v;
                else if (!tail_last(e.gpu, &old)) host->gpu_read(e.gpu, &old, 4);
                v = old + e.value;
            }
            // ((Triforce) RX_VK_TAIL_EARLY, the early tail (tail_early.h): in a frame's tail the word is held, and written before the
            // tail's commands once the tail is judged at its recording's end (tail_early_record), else at that end (tail_end). Not
            // with RX_VK_EVENT_EARLY's write below either: the two are not for one run)
            if (tail_hold(cmd, e.gpu, v)) break;
            // ((Triforce) RX_VK_EVENT_BARRIER, barrier_rules.h: the word written right after the next full barrier on this command
            // buffer, the pass going on; a second signal of a held word is held after the first, written after it in order)
            BufferRef word{};
            const bool hold = (!held_n || event_writes_held(cmd)) &&
                              barrier_rules::event_hold(event_late_on(), par_active.load(std::memory_order_relaxed), held_n, kHeldWrites);
            if (hold) {   // (its buffer bound now, as gpu_write below binds it)
                memory_bind_event_write(true);
                word = gpu_buffer_bind(e.gpu, 4, true);
                memory_bind_event_write(false);
            }
            if (hold && word && !(word.offset & 3)) {
                held_writes[held_n++] = {e.gpu, v, word.buffer, word.offset};
                event_writes_hold(cmd);
                st_signals_held.fetch_add(1, std::memory_order_relaxed);
            } else if (hold) {   // (outside the pools or unaligned: on the CPU now, as gpu_write writes it)
                guest_cpu_write(e.gpu, &v, 4);
            } else {
                end_pass(cmd);
                GprofSpan gp(cmd, "event signal (barrier, write, barrier)");
                full_barrier(cmd);
                memory_bind_event_write(true);   // (Triforce: not a write-back the captures of its page wait for)
                gpu_write(cmd, e.gpu, &v, 4);
                memory_bind_event_write(false);
            }
            {   // (Triforce, 11-14, the lab) RX_VK_EVENT_EARLY=1: the word reaches the game's memory as the replay passes the
                // signal, not when the GPU has run it and its write-back has landed. OoT's Presentation thread polls its
                // frame's event (nvnEventGetValue) before it presents and lets the next frame's command buffers be built:
                // that poll ends at the GPU's end of the frame. With this it ends at the replay's end of it, the GPU's tail
                // (and the write-back, and the poll's own sleep) no longer in the frame's cycle. The game then writes its
                // next frame's memory while the GPU still reads this frame's
                static const bool early = getenv("RX_VK_EVENT_EARLY") && atoi(getenv("RX_VK_EVENT_EARLY")) != 0;
                if (early) guest_cpu_write(e.gpu, &v, 4);
            }
            break;
        }
        case NOP_WAIT_EVENT: {   // (a wait for an event another queue's work signals: submit_job orders them)
            if (worker || second_eye) break;
            const auto w = payload<nvn_p_wait_event>(a, avail);
            ev_cpu_apply();
            const uint32_t have = event_value_in(ev_values, w.gpu);
            if (event_wait_met(have, w.mode, w.value)) {
                // (met by a signal of the CPU's that no capture follows: stopped here once, for resume_queue's capture)
                if (suspend_ok && p != met_resumed_at && met_wait_capture_on() && cpu_signal_uncaptured(w.gpu)) {
                    st_met_stops++;
                    suspend_at = p;
                    return;
                }
                st_waits_met++;
                // ((Triforce) RX_VK_EVENT_BARRIER: the signal it waits for drained nothing; its write still held, the work after this
                // wait goes behind a full barrier, which writes it: after the signalling queue's work before the signal)
                if (!dry && barrier_rules::wait_barrier(held_n && held_write(w.gpu) && event_writes_held(cmd))) {
                    end_pass(cmd);
                    full_barrier(cmd, "barrier (a wait whose signal's write was held)");
                    st_waits_barred.fetch_add(1, std::memory_order_relaxed);
                }
            } else if (suspend_ok) {   // (on once that work is replayed; a dry pass: its part up to here)
                suspend_at = p;
                return;
            } else {
                st_waits_unmet++;
                static int logged;
                if (logged++ < 20 || st_waits_unmet % 5000 == 0)
                    logf("vk: a wait not met in replay order: event %#llx wants %s %u, has %u (submit %llu; %lld met, %lld "
                         "not)", (unsigned long long)w.gpu, w.mode == 0 ? "==" : ">=", w.value, have,
                         (unsigned long long)st_submits, (long long)st_waits_met, (long long)st_waits_unmet);
            }
            break;
        }
        case NOP_REPORT_COUNTER: {
            if (second_eye) break;
            if (worker) {   // (written by the dry pass, in stream order)
                if (occ_live) {   // (Triforce, RX_VK_OCC_QUERY: counted by the queries of the draws this segment recorded)
                    const auto c = payload<nvn_p_counter>(a, avail);
                    if ((uint32_t)c.type == NVN_COUNTER_TYPE_SAMPLES_PASSED)
                        occ_report_measure(cmd, c.addr, replay_stream_pos(), (c.type & NVN_COUNTER_WRITTEN) == 0);
                }
                break;
            }
            const auto c = payload<nvn_p_counter>(a, avail);
            const bool flag_written = (c.type & NVN_COUNTER_WRITTEN) != 0;   // (a clear flag: nvn_native.c wrote it as it was recorded)
            const bool samples = (uint32_t)c.type == NVN_COUNTER_TYPE_SAMPLES_PASSED;
            // (timestamps on the guest tick clock in counter ticks (19.2 MHz, nvnDeviceGetTimestampInNanoseconds
            // converts), the replay's time; occlusion counts grow with every draw, as in the WebGPU renderer)
            // (the GPU's time as the game measures it: from the frame's present on, at RX_VK_TS_SCALE (default 0.1)
            // times the real clock. The reports are written as the replay records them, so the real clock gave the
            // replay's time and its lag, not the GPU's: MKW's dynamic resolution moved every frame (each new size a
            // new set of ~20 render targets, re-registered textures, 20-25 ms of replay a frame) and kept low. The
            // GPU takes 6-7 ms a frame at the resolution it then holds. RX_VK_TS_SCALE=1: the real clock;
            // RX_VK_TS_GLOBAL=1: scaled from the start, not from each present.)
            static const double ts_scale = getenv("RX_VK_TS_SCALE") ? atof(getenv("RX_VK_TS_SCALE")) : 0.1;
            static const bool ts_global = getenv("RX_VK_TS_GLOBAL") != nullptr;
            static uint64_t ts_base = 0;
            uint64_t ns = host->ticks() * 32;
            if (!samples) {   // (a timestamp: the frame's span between its first and last, for ts_dyn_present)
                if (!ts_first_ns) ts_first_ns = ns;
                ts_last_ns = ns;
            }
            const double scale_now = ts_dyn_on() ? ts_dyn_scale : ts_scale;
            if (scale_now != 1.0) {
                const uint64_t base = ts_global ? (ts_base ? ts_base : (ts_base = ns)) : std::min(ns, ts_anchor_ns ? ts_anchor_ns : ns);
                ns = base + (uint64_t)((double)(ns - base) * scale_now);
            }
            // (hookshot) Every samples-passed report reads 4096: everything visible. The count of 16 a draw since the reset went
            // up and down from frame to frame, and OoT's sun visibility followed it: for one frame in ~70 the sunlight left the
            // ground and the haze brightened over the whole picture (one-frame flicker, most of it at load-in; 30-52 per 2,700
            // frames in Kokiri, 4-6 with this, RX 7900 GRE). RX_VK_OCC_FIXED=<n>: that value; -1: the per-draw count as before
            static const int64_t occ_fixed = getenv("RX_VK_OCC_FIXED") ? atoll(getenv("RX_VK_OCC_FIXED")) : 4096;
            const uint64_t count = samples ? (occ_fixed >= 0 ? (uint64_t)occ_fixed : s.samples_passed) : 0;
            const uint64_t rec[2] = {count, ns * 12 / 625};
            if (dump_on())
                logf("vk: dump-op %03d REPORT_COUNTER type %d at %#llx: %llu", dump_seq(), (int)c.type,
                     (unsigned long long)c.addr, (unsigned long long)rec[0]);
            // (written now, in stream order, not on the GPU timeline: SetRenderEnableConditional reads these words at
            // replay time, and MKW gates clears with them as TOTK does (the CPU writes 1 to ask for a clear, the report
            // after the clear resets it). A GPU-timeline write left the 1 in place for the stream's later conditions on
            // the same words, depending on how far the GPU was: extra clears of the HDR target, black frames at random;
            // and its late write could undo the game's next request. No pass ends for it either.)
            const auto write_record = [&] {
                if (flag_written) guest_cpu_write(c.addr + 8, rec + 1, 8);
                else guest_cpu_write(c.addr, rec, sizeof rec);
                memory_cpu_owned(host->gpu_guest(c.addr), sizeof rec);   // (vk_memory.cpp: kept out of the mirrors' write-backs)
            };
            // (Triforce, 11-17) RX_VK_OCC_QUERY=1: the record written here as before, 4096 for the count; the draws since the
            // reset are counted by occlusion queries (recorded here, or by the segment's thread after the dry pass), and once
            // the GPU is done the count goes over the 4096 if this is still the newest report at the address
            // ("occlusion queries" above). The placeholder's write and its entry under occ_mu: no count lands between them.
            // Another counter type (or a clear flag's report) at the address is the newest there from now on: no count of
            // an earlier samples-passed report is written over it, and a condition reads it from memory as before
            if (samples && occ_live) {
                const uint64_t pos = occ_pos(dry);
                {
                    std::lock_guard lk(occ_mu);
                    occ_placed(c.addr, pos, dry, flag_written, count);
                    write_record();
                }
                if (!dry) occ_report_measure(cmd, c.addr, pos, !flag_written);
            } else if (occ_live) {
                std::lock_guard lk(occ_mu);
                occ_rewritten(c.addr, 16, true);
                write_record();
            } else {
                write_record();
            }
            break;
        }
        case NOP_RESET_COUNTER: {
            if (second_eye) break;
            const auto c = payload<nvn_p_counter>(a, avail);
            if (c.type == NVN_COUNTER_TYPE_SAMPLES_PASSED) {
                s.samples_passed = 0;
                if (occ_live && !dry) occ_reset(cmd);   // (Triforce, RX_VK_OCC_QUERY: counting by occlusion queries from here)
            }
            break;
        }
        case NOP_COPY_B2B: {
            if (dry) break;
            ParLock lk;
            const auto c = payload<nvn_p_copy_bb>(a, avail);
            BufferRef src = gpu_buffer_bind(c.src, c.size, false), dst = gpu_buffer_bind(c.dst, c.size, true);
            {   // (RX_VK_WATCH_RANGE=<lo>:<hi>: buffer copies into it or out of it, 400 lines)
                static const std::pair<uint64_t, uint64_t> range = [] {
                    unsigned long long lo = 0, hi = 0;
                    if (const char* e = getenv("RX_VK_WATCH_RANGE")) sscanf(e, "%llx:%llx", &lo, &hi);
                    return std::pair<uint64_t, uint64_t>{lo, hi};
                }();
                static int logged;
                const bool hit = range.second && ((c.dst < range.second && c.dst + c.size > range.first) ||
                                                  (c.src < range.second && c.src + c.size > range.first));
                if (hit && logged++ < 400)
                    logf("vk: watch range buffer copy %#llx -> %#llx (%#llx bytes): source %s, destination %s", (unsigned long long)c.src,
                         (unsigned long long)c.dst, (unsigned long long)c.size, src ? "bound" : "NOT bound",
                         dst ? "bound" : "NOT bound (on the CPU)");
            }
            end_pass(cmd);
            GprofSpan gp(cmd, "copy buffer->buffer (with its barriers)");
            gp.bytes = c.size;
            full_barrier(cmd);
            if (src && dst) {
                const VkBufferCopy r{src.offset, dst.offset, c.size};
                vkCmdCopyBuffer(cmd, src.buffer, dst.buffer, 1, &r);
                const uint64_t guest = host->gpu_guest(c.dst);
                if (guest) memory_stamp_gpu(guest, c.size);
            } else {   // (outside the pools: on the CPU)
                for (uint64_t done = 0; done < c.size;) {
                    uint8_t buf[65536];
                    const uint64_t k = std::min<uint64_t>(sizeof buf, c.size - done);
                    if (!host->gpu_read(c.src + done, buf, k) || !guest_cpu_write(c.dst + done, buf, k)) break;
                    done += k;
                }
            }
            full_barrier(cmd);
            break;
        }
        case NOP_CLEAR_BUF: {   // (hookshot) nvnCommandBufferClearBuffer: on the GPU in order, as a buffer copy
            const auto c0 = payload<nvn_p_clear_buf>(a, avail);
            // (the small ones are the counters the reports and conditions use, which happen here on the CPU in stream order. Left
            // to the GPU, a clear earlier in the stream reached guest memory after a later report and wiped it, as far as the GPU
            // was behind: lights and whole rooms switched off by their conditions for a frame. RX_VK_CLEAR_CPU_MAX=0: on the GPU)
            static const uint64_t cpu_max = getenv("RX_VK_CLEAR_CPU_MAX") ? (uint64_t)atoll(getenv("RX_VK_CLEAR_CPU_MAX")) : 256;
            const bool in_stream = c0.size && c0.size <= cpu_max;
            if (in_stream && !worker) {
                uint32_t words[64];
                for (auto& w : words) w = c0.value;
                if (occ_live) {   // (Triforce, RX_VK_OCC_QUERY: a samples-passed record it covers is the clear's from now on)
                    std::lock_guard lk(occ_mu);
                    occ_rewritten(c0.dst, std::min<uint64_t>(c0.size, sizeof words), false);
                    guest_cpu_write(c0.dst, words, std::min<uint64_t>(c0.size, sizeof words));
                } else {
                    guest_cpu_write(c0.dst, words, std::min<uint64_t>(c0.size, sizeof words));   // (hookshot: not past words)
                }
            }
            if (dry) break;
            ParLock lk;
            const auto c = c0;
            if (!c.size) break;
            BufferRef dst = gpu_buffer_bind(c.dst, c.size, true);
            {   // (EvilOOT: RX_VK_WATCH_RANGE, the clears into it too)
                unsigned long long lo = 0, hi = 0;
                static const char* e = getenv("RX_VK_WATCH_RANGE");
                if (e) sscanf(e, "%llx:%llx", &lo, &hi);
                static int logged;
                if (hi && c.dst < hi && c.dst + c.size > lo && logged++ < 400)
                    logf("vk: watch range buffer clear %#llx (%#llx bytes) to %#x: %s", (unsigned long long)c.dst,
                         (unsigned long long)c.size, (unsigned)c.value, dst ? "on the GPU" : "NOT bound");
            }
            end_pass(cmd);
            GprofSpan gp(cmd, "clear buffer (with its barriers)");
            gp.bytes = c.size;
            full_barrier(cmd);
            if (dst && !(dst.offset & 3) && !(c.size & 3)) {
                vkCmdFillBuffer(cmd, dst.buffer, dst.offset, c.size, c.value);
                const uint64_t guest = host->gpu_guest(c.dst);
                if (guest && !in_stream) memory_stamp_gpu(guest, c.size);
            } else if (!in_stream) {   // (outside the pools or unaligned: on the CPU)
                uint32_t buf[1024];
                for (auto& w : buf) w = c.value;
                for (uint64_t done = 0; done < c.size;) {
                    const uint64_t k = std::min<uint64_t>(sizeof buf, c.size - done);
                    if (!guest_cpu_write(c.dst + done, buf, k)) break;
                    done += k;
                }
            }
            full_barrier(cmd);
            break;
        }
        // (Triforce) in the dry pass a copy's and a texture clear's destination is marked as the GPU's, in stream order, as a
        // draw's targets are (dry_mark_written): vk_xfer.cpp, "the parallel replay's dry pass". The copies the CPU makes
        // (ASTC blocks into a texture's storage) are made there, and not again by the worker
        case NOP_COPY_B2T:
            if (dry && dry_copies_on()) dry_copy_b2t(s, payload<nvn_p_copy_bt>(a, avail));
            if (!dry) { ParLock lk; copy_b2t(cmd, s, payload<nvn_p_copy_bt>(a, avail), true, worker && dry_copies_on()); }
            break;
        case NOP_COPY_T2B: if (!dry) { ParLock lk; copy_b2t(cmd, s, payload<nvn_p_copy_bt>(a, avail), false); } break;
        case NOP_COPY_T2T:
            if (dry && dry_copies_on()) dry_copy_t2t(payload<nvn_p_copy_tt>(a, avail));
            if (!dry) { ParLock lk; copy_t2t(cmd, s, payload<nvn_p_copy_tt>(a, avail)); }
            break;
        case NOP_CLEAR_TEX:
            if (dry && dry_copies_on()) dry_clear_tex(payload<nvn_p_clear_tex>(a, avail));
            if (!dry) { ParLock lk; clear_tex(cmd, s, payload<nvn_p_clear_tex>(a, avail)); }
            break;
        case NOP_UPDATE_UB: {
            const auto u = payload<nvn_p_update_ub>(a, avail);
            if (worker) {   // (appended by the dry pass: the draws after it read it from here on)
                // (hookshot) counted only when the dry pass appended it (the same test as below): an update of no bytes, or of more
                // than the stream holds, is not in ub_updates, and counting it moved every later draw of the segment one update ahead
                if (u.size && u.size <= avail - sizeof u) ub_limit++, ub_gen++;
                break;
            }
            if (dump_on() && u.size && u.size <= avail - sizeof u) {   // (in a dump: each update, its first words)
                float f[12] = {};
                std::memcpy(f, a + sizeof u, std::min<size_t>(sizeof f, u.size));
                logf("vk: dump-op %03d UPDATE_UB %#llx +%#x: %.5g %.5g %.5g %.5g | %.5g %.5g %.5g %.5g | %.5g %.5g %.5g %.5g", dump_seq(),
                     (unsigned long long)u.dst, (unsigned)u.size, f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7], f[8], f[9], f[10], f[11]);
            }
            if (u.size && u.size <= avail - sizeof u) {
                UbUpdate up{rec_value_now, u.dst, std::vector<uint8_t>(a + sizeof u, a + sizeof u + u.size)};
                {
                    UbGrowGuard g;   // (RX_VK_SEG_EARLY: helpers may read the list while the dry pass appends)
                    ub_updates.push_back(std::move(up));
                }
                ub_list_epoch.fetch_add(1, std::memory_order_relaxed);
                ub_gen++;
                st_ub_updates++;
            }
            break;
        }
        // ---- state ----
        case NOP_SET_RT: s.rt = payload<nvn_p_set_rt>(a, avail), s.rt_serial++; break;
        case NOP_VIEWPORTS: {
            const auto v = payload<nvn_p_viewports>(a, avail);
            for (int i = 0; i < v.n && v.first + i < 16; i++) std::memcpy(s.viewport[v.first + i], v.v[i], 16);
            break;
        }
        case NOP_SCISSOR: {
            const auto c = payload<nvn_p_scissor>(a, avail);
            s.scissor[0] = c.x, s.scissor[1] = c.y, s.scissor[2] = c.w, s.scissor[3] = c.h;
            break;
        }
        case NOP_DEPTH_RANGE: {
            const auto d = payload<nvn_p_depth_range>(a, avail);
            s.depth_near = d.n, s.depth_far = d.f;
            break;
        }
        case NOP_BIND_PROGRAM: {
            const auto b = payload<nvn_p_bind_program>(a, avail);
            // (the same program bound again: its descriptors already stand)
            const bool same = b.prog && s.has_prog ? std::memcmp(&s.prog, b.prog, sizeof s.prog) == 0 : !b.prog && !s.has_prog;
            if (!same) s.bind_gen++;
            if (b.prog) s.prog = *b.prog;
            s.has_prog = b.prog != nullptr && b.prog->nstage > 0;
            break;
        }
        case NOP_BIND_STATE: {
            const auto b = payload<nvn_p_bind_state>(a, avail);
            switch (b.kind) {
            case 0: {
                nvn_blend_st st;
                std::memcpy(&st, b.bytes, sizeof st);
                s.blend[st.target & 7] = st;
                break;
            }
            case 1: std::memcpy(&s.color, b.bytes, sizeof s.color); break;
            case 2: std::memcpy(&s.chmask, b.bytes, sizeof s.chmask); break;
            case 3: std::memcpy(&s.ms, b.bytes, sizeof s.ms); break;
            case 4: std::memcpy(&s.poly, b.bytes, sizeof s.poly); break;
            case 5: std::memcpy(&s.ds, b.bytes, sizeof s.ds); break;
            default: break;
            }
            break;
        }
        case NOP_BIND_VATTR: {
            const auto v = payload<nvn_p_bind_vattr>(a, avail);
            std::memset(s.vattr, 0, sizeof s.vattr);
            for (int i = 0; i < v.n && i < 16; i++) s.vattr[i] = v.st[i];
            s.nvattr = std::min(v.n, 16);
            break;
        }
        case NOP_BIND_VSTREAM: {
            const auto v = payload<nvn_p_bind_vstream>(a, avail);
            for (int i = 0; i < v.n && i < 16; i++) s.vstream[i] = v.st[i];
            break;
        }
        case NOP_BIND_VBUF: {
            const auto v = payload<nvn_p_bind_vbuf>(a, avail);
            for (int i = 0; i < v.n && v.first + i < 16; i++) s.vbuf[v.first + i] = v.r[i];
            break;
        }
        case NOP_BIND_BUFS: {
            auto b = payload<nvn_p_bind_bufs>(a, avail);
            // (deferred binds: the ranges as the game's array held them at the submit, which the host copied into
            // the recording then (nvn_native.c resolve_deferred). Read again here, at the replay, the array was
            // often the next frame's already (MKW refills it as soon as the submit returns): the terrain patches
            // took other patches' placements (holes in the far terrain, the minimap's triangles). RX_VK_DEFERRED_LATE=1:
            // read at the replay, as before.)
            {   // (EvilOOT, RX_VK_LOG_DEFERRED=1: compute's deferred binds, as at the submit and as the array holds them now)
                static const bool on = getenv("RX_VK_LOG_DEFERRED") != nullptr;
                static std::atomic<int> told{0};
                if (on && b.src && b.stage == 5 && told < 400) {
                    NVNbufferRange now[16]{};
                    const int n = std::clamp(b.n, 0, 16);
                    host->gpu_read(b.src, now, (uint64_t)n * sizeof(NVNbufferRange));
                    for (int i = 0; i < n && told < 400; i++, told++)
                        logf("vk: deferred %s stage 5 slot %d (array %#llx): submit %#llx+%#llx, now %#llx+%#llx%s", b.ssbo ? "ssbo" : "ubo",
                             b.first + i, (unsigned long long)b.src, (unsigned long long)b.r[i].address, (unsigned long long)b.r[i].size,
                             (unsigned long long)now[i].address, (unsigned long long)now[i].size,
                             now[i].address != b.r[i].address || now[i].size != b.r[i].size ? "  DIFFERS" : "");
                }
            }
            if (b.src && deferred_late()) {
                const int n = std::clamp(b.n, 0, 16);
                std::memset(b.r, 0, sizeof b.r);
                host->gpu_read(b.src, b.r, (uint64_t)n * sizeof(NVNbufferRange));
            }
            for (int i = 0; i < b.n && i < 16; i++) {
                const int index = b.first + i;
                if (b.stage < 0 || b.stage >= kNvnStages || index < 0 || index >= 16) continue;
                {
                    static const bool on = getenv("RX_VK_LOG_MESH_BINDS") != nullptr;
                    static std::atomic<int> told{0};
                    if (on && b.stage >= 6 && b.r[i].size != 0x100 && told++ < 300)
                        logf("vk: bind (many) %s stage %d index %d addr %#llx size %#llx", b.ssbo ? "ssbo" : "ubo", b.stage, index,
                             (unsigned long long)b.r[i].address, (unsigned long long)b.r[i].size);
                }
                nvn_p_bind_buf& u = (b.ssbo ? s.ssbo : s.ubo)[b.stage][index];
                if (!buf_unchanged(u.stage, u.index, u.addr, u.size, b.stage, index, b.r[i].address, b.r[i].size)) {
                    s.bind_gen++;
                    if (b.ssbo) s.ssbo_gen[b.stage] = s.bind_gen;
                }
                u.stage = b.stage, u.index = index, u.addr = b.r[i].address, u.size = b.r[i].size;
            }
            break;
        }
        case NOP_BIND_UBO: case NOP_BIND_SSBO: {
            const auto b = payload<nvn_p_bind_buf>(a, avail);
            if (b.stage >= kNvnStages) log_stage_bind(h.op, b.stage);
            {   // (hookshot) RX_VK_LOG_MESH_BINDS=1: what the game binds to the task and mesh stages, 80 lines
                static const bool on = getenv("RX_VK_LOG_MESH_BINDS") != nullptr;
                static std::atomic<int> told{0};
                if (on && b.stage >= 6 && b.size != 0x100 && told++ < 300)
                    logf("vk: bind %s stage %d index %d addr %#llx size %#llx", h.op == NOP_BIND_UBO ? "ubo" : "ssbo", b.stage, b.index,
                         (unsigned long long)b.addr, (unsigned long long)b.size);
            }
            if (b.stage >= 0 && b.stage < kNvnStages && b.index >= 0 && b.index < 16) {
                nvn_p_bind_buf& u = (h.op == NOP_BIND_UBO ? s.ubo : s.ssbo)[b.stage][b.index];
                if (!buf_unchanged(u.stage, u.index, u.addr, u.size, b.stage, b.index, b.addr, b.size)) {
                    s.bind_gen++;
                    if (h.op == NOP_BIND_SSBO) s.ssbo_gen[b.stage] = s.bind_gen;
                }
                u = b;
            }
            break;
        }
        case NOP_BIND_TEX: case NOP_BIND_SAMP: case NOP_BIND_IMG: {
            nvn_p_bind_handles b;
            std::memset(&b, 0, sizeof b);
            std::memcpy(&b, a, std::min<size_t>(sizeof b, h.size - 8));
            if (b.src && deferred_late()) {   // (deferred: the handles as of the submit, as the ranges above)
                const int n = std::clamp(b.n, 0, 32);
                std::memset(b.h, 0, sizeof b.h);
                host->gpu_read(b.src, b.h, (uint64_t)n * 8);
            }
            if (b.stage >= kNvnStages) log_stage_bind(h.op, b.stage);
            if (b.stage < 0 || b.stage >= kNvnStages || b.first < 0) break;
            uint64_t* to = h.op == NOP_BIND_TEX ? s.tex[b.stage] : h.op == NOP_BIND_SAMP ? s.samp[b.stage] : s.img[b.stage];
            const int lim = h.op == NOP_BIND_IMG ? 32 : 128;
            int n = 0;
            while (n < b.n && b.first + n < lim) n++;
            if (!handles_unchanged(to + b.first, b.h, n)) {   // (the same handles: the draw keeps its descriptors)
                s.bind_gen++;
                s.tex_gen[b.stage] = s.bind_gen;
            }
            for (int k = 0; k < n; k++) to[b.first + k] = b.h[k];
            break;
        }
        case NOP_STENCIL: {
            const auto st = payload<nvn_p_stencil>(a, avail);
            for (int f = 0; f < 2; f++) {
                if (!(st.face & (1 << f))) continue;
                if (st.which == 0) s.stencil_value_mask[f] = (uint32_t)st.value_mask;
                else if (st.which == 1) s.stencil_mask[f] = (uint32_t)st.mask;
                else s.stencil_ref[f] = (uint32_t)st.ref;
            }
            break;
        }
        case NOP_POLY_OFFSET: {
            const auto o = payload<nvn_p_poly_offset>(a, avail);
            s.poly_offset[0] = o.factor, s.poly_offset[1] = o.units, s.poly_offset[2] = o.clamp;
            break;
        }
        case NOP_BLEND_COLOR: std::memcpy(s.blend_color, payload<nvn_p_blend_color>(a, avail).rgba, 16); break;
        case NOP_PRIMITIVE_RESTART: {
            const auto r = payload<nvn_p_restart>(a, avail);
            s.restart = r.enable != 0, s.restart_index = (uint32_t)r.index;
            break;
        }
        case NOP_DEPTH_CLAMP: s.depth_clamp = payload<nvn_p_flag>(a, avail).value != 0; break;
        case NOP_RASTER_DISCARD: s.raster_discard = payload<nvn_p_flag>(a, avail).value != 0; break;
        case NOP_RENDER_ENABLE:
            s.render_enabled = payload<nvn_p_flag>(a, avail).value != 0;
            if (occ_live && !worker && occ_cond_off == &s) occ_cond_off = nullptr;   // (Triforce: no condition's from here)
            if (occ_live && worker && occ_seg_off == &s) occ_seg_off = nullptr;     // (11-22: a segment's, as above)
            if (dump_on()) logf("vk: dump-op %03d RENDER_ENABLE %d", dump_seq(), (int)s.render_enabled);
            break;
        case NOP_RENDER_COND: {   // (read on the CPU for now; VK_EXT_conditional_rendering later)
            if (worker) {   // (as the dry pass found it, with the reports before it written and none after)
                UbReadGuard g;   // (RX_VK_SEG_EARLY: the dry pass may still append)
                // ((11-22) 1 on, 0 off, 2 off from a written count: occ_gate_note)
                const uint8_t v = cond_at < par_conds_n.load(std::memory_order_acquire) ? par_conds[cond_at] : 1;
                s.render_enabled = v == 1;
                occ_seg_off = v == 2 ? &s : nullptr;
                cond_at++;
                break;
            }
            const auto r = payload<nvn_p_render_cond>(a, avail);
            uint64_t x = r.x, y = r.y;
            if (!r.snapped) {
                host->gpu_read(r.addr, &x, 8);
                host->gpu_read(r.addr + 16, &y, 8);
            }
            s.render_enabled = r.mode == 0 ? x == y : x != y;
            // (Triforce, RX_VK_OCC_QUERY: a samples-passed word whose count is still to come renders; one whose count was
            // written is read from memory as above, where a 0 skips; "occlusion queries" above)
            if (occ_live) {
                if (r.snapped) occ_cond_off = nullptr;
                else occ_cond(s, r.addr, (int)r.mode, x, y, &s.render_enabled);
            }
            {   // (RX_VK_COND_ALWAYS=1 (test): every condition holds. The frame log's dark frames dump the last ones)
                static const bool always = getenv("RX_VK_COND_ALWAYS") != nullptr;
                const uint32_t at = cond_ring_at++ % (1 << 15);
                cond_ring[at] = {presents_now, r.addr, x, y, (int)r.mode, s.render_enabled};
                if (always) s.render_enabled = true;
            }
            if (dry) {   // (RX_VK_SEG_EARLY: the lock only when the append moves the buffer; the count published after it)
                // ((11-22) 2: off from a written count, for the segment's occ_gate_note)
                const uint8_t v = s.render_enabled ? 1 : occ_live && occ_cond_off == &s ? 2 : 0;
                if (par_conds.size() == par_conds.capacity()) {
                    UbGrowGuard g;
                    par_conds.push_back(v);
                } else {
                    par_conds.push_back(v);
                }
                par_conds_n.store(par_conds.size(), std::memory_order_release);
            }
            if (dump_on())
                logf("vk: dump-op %03d RENDER_COND mode %d at %#llx: %llu vs %llu: %s", dump_seq(), r.mode,
                     (unsigned long long)r.addr, (unsigned long long)x, (unsigned long long)y,
                     s.render_enabled ? "on" : "off");
            break;
        }
        case NOP_SET_TEX_POOL: case NOP_SET_SAMP_POOL:
            s.bind_gen++;
            for (int k = 0; k < kNvnStages; k++) s.tex_gen[k] = s.bind_gen;
            break;
        case NOP_COPY_STRIDE: s.copy_stride = payload<nvn_p_copy_stride>(a, avail).stride; break;
        case NOP_PUSH_CONST: {   // (hookshot) compute push constants, kept in the state (vk_bank.cpp serves them from c0)
            const auto u = payload<nvn_p_push_const>(a, avail);
            if (u.size && u.size <= avail - sizeof u && (uint64_t)u.offset + u.size <= sizeof s.cs_push) {
                const uint8_t* src = a + sizeof u;
                const bool same = (uint64_t)u.offset + u.size <= s.cs_push_n && std::memcmp(s.cs_push + u.offset, src, u.size) == 0;
                std::memcpy(s.cs_push + u.offset, src, u.size);
                s.cs_push_n = std::max<uint32_t>(s.cs_push_n, u.offset + u.size);
                if (!same) s.bind_gen++;
            }
            break;
        }
        case NOP_BARRIER:
            if (dry) break;
            {
                const int32_t bits = payload<int32_t>(a, avail);
                {
                    std::lock_guard lk(st_barrier_flags_mu);
                    st_barrier_flags[bits]++;
                }
                end_pass(cmd);
                game_barrier(cmd, bits);   // ((Triforce, 12-02) full, or the fragment side alone: vk_texture.cpp)
            }
            st_barriers++;
            break;
        // ---- work ----
        case NOP_CLEAR_COLOR:
            // (hookshot) in the dry pass a clear marks its pass's targets as the GPU's, as a draw does (dry_mark_written): the clear
            // opens a pass on the worker, and that marks them (begin_pass), but only when the worker gets there. A target the game
            // clears in one segment and samples in a later one was still "never written" for the later segment when it was
            // recorded first: it uploaded what the target's memory held, an upload that runs after the clear. 13 of them in 4,300
            // presents of Castle Town's market with the camera turning, each an 853 x 480 target made that frame ("written in
            // segment N, uploaded by the later segment N+2; written by: a pass's colour target"), among 38 one-frame flashes
            // against 9 on one thread. RX_VK_NO_DRY_CLEARS=1: as before
            if (occ_live && !worker) occ_skip_note(s, true);   // (Triforce: one a written count's condition skips, counted)
            if (s.render_enabled && dry && dry_clears_on()) dry_mark_written(s, false, true);
            if (s.render_enabled && !dry) {
                const auto c = payload<nvn_p_clear_color>(a, avail);
                clear_color_target(cmd, s, c.index, c.rgba, (uint32_t)c.mask);
            }
            break;
        case NOP_CLEAR_DS:
            if (occ_live && !worker) occ_skip_note(s, true);   // (Triforce: as NOP_CLEAR_COLOR above)
            if (s.render_enabled && dry && dry_clears_on()) dry_mark_written(s, false, true);   // (as NOP_CLEAR_COLOR above)
            if (s.render_enabled && !dry) {
                const auto c = payload<nvn_p_clear_ds>(a, avail);
                clear_depth_stencil(cmd, s, c.depth, c.depth_mask != 0, (uint32_t)c.stencil, (uint32_t)c.stencil_mask);
            }
            break;
        case NOP_DRAW: {
            const auto d = payload<nvn_p_draw>(a, avail);
            if (s.render_enabled && !s.raster_discard && !dry) {
                DrawArgs da;
                da.prim = d.prim, da.first = d.first, da.count = d.count;
                da.base_instance = d.base_instance, da.instances = d.instances;
                draw(cmd, s, da);
            }
            s.samples_passed += 16;
            break;
        }
        case NOP_DRAW_IDX: {
            const auto d = payload<nvn_p_draw_idx>(a, avail);
            if (s.render_enabled && !s.raster_discard && !dry) {
                DrawArgs da;
                da.prim = d.prim, da.indexed = true, da.itype = d.itype, da.count = d.count;
                da.base_vertex = d.base_vertex, da.base_instance = d.base_instance, da.instances = d.instances;
                da.ibuf = d.ibuf;
                draw(cmd, s, da);
            }
            s.samples_passed += 16;
            break;
        }
        case NOP_DRAW_INDIRECT: {
            const auto d = payload<nvn_p_draw_indirect>(a, avail);
            if (s.render_enabled && !s.raster_discard && !dry) {
                DrawArgs da;
                da.prim = d.prim, da.indexed = d.indexed != 0, da.itype = d.itype;
                da.indirect = d.indirect, da.count_addr = d.count_addr, da.max = d.max, da.stride = d.stride;
                da.ibuf = d.ibuf;
                draw(cmd, s, da);
            }
            s.samples_passed += 16;
            break;
        }
        case NOP_DRAW_MESH: {
            const auto d = payload<nvn_p_draw_mesh>(a, avail);
            static int logged_mesh;   // (counted only while it logs, as mesh_program_locked's)
            if (logged_mesh < 8 && ++logged_mesh)
                logf("vk: mesh draw kind %d: %d %d %d, indirect %#llx count %#llx max %d stride %d", d.kind, d.x, d.y,
                     d.z, (unsigned long long)d.indirect, (unsigned long long)d.count_addr, d.max, d.stride);
            if (s.render_enabled && !s.raster_discard && !dry) {
                DrawArgs da;
                da.mesh = true;
                // (DrawMeshTasks(first, count): the count of task workgroups, as Eden draws NVN2's mesh draws; a
                // first task other than 0 has no Vulkan counterpart)
                da.groups[0] = d.y, da.groups[1] = 1, da.groups[2] = 1;
                if (d.kind == 0) da.first_task = d.x;   // (hookshot: the task programs add it, vk_draw.cpp's mesh_args)
                da.indirect = d.indirect, da.count_addr = d.count_addr, da.max = d.max, da.stride = d.stride;
                if (da.indirect) mesh_ahead_note(p, end);   // ((Triforce) RX_VK_MESH_AHEAD: its op and its run's next draws)
                draw(cmd, s, da);
            }
            s.samples_passed += 16;
            break;
        }
        case NOP_DISPATCH: {
            const auto d = payload<nvn_p_dispatch>(a, avail);
            if (s.render_enabled && !dry) tail_at_dispatch(cmd, s);   // ((Triforce) the early tail: it may begin here)
            if (s.render_enabled && !dry) dispatch(cmd, s, (uint32_t)d.x, (uint32_t)d.y, (uint32_t)d.z, 0);
            break;
        }
        case NOP_DISPATCH_INDIRECT: {
            const auto d = payload<nvn_p_dispatch_indirect>(a, avail);
            if (s.render_enabled && !dry) tail_at_dispatch(cmd, s);
            if (s.render_enabled && !dry) dispatch(cmd, s, 1, 1, 1, d.addr);
            break;
        }
        default: break;
        }
        if (h.op == NOP_DRAW || h.op == NOP_DRAW_IDX || h.op == NOP_DRAW_INDIRECT || h.op == NOP_DRAW_MESH ||
            h.op == NOP_DISPATCH || h.op == NOP_DISPATCH_INDIRECT) {
            if (occ_live && !worker) occ_skip_note(s, false);   // (Triforce: one a written count's condition skips, counted)
            if (occ_live && !dry && h.op != NOP_DISPATCH && h.op != NOP_DISPATCH_INDIRECT) occ_gate_note(s, worker);   // (11-22)
            if (dry) {
                const bool compute = h.op == NOP_DISPATCH || h.op == NOP_DISPATCH_INDIRECT;
                if (s.render_enabled && (compute || !s.raster_discard)) dry_mark_written(s, compute, dry_work == 0);
                if (++dry_work % par_point_every() == 0) {
                    // ((Triforce, 11-22, REPLAY-14) on Intel the point is made at the next plain draw: the loop's top)
                    if (split_before_draw_on()) dry_point_wanted = true;
                    // (RX_VK_SEG_EARLY: the early path takes one point a boundary; a point it does not take is not copied: ~27 KB of state)
                    else if (!seg_early_hook || seg_early_hook->wants(dry_work, p + h.size)) {
                        par_points.push_back({p + h.size, s, ub_updates.size(), par_conds.size(), dry_work});
                        if (seg_early_hook) seg_early_hook->on_point(par_points.back());
                    }
                }
            } else {
                stream_work++;   // (Triforce: counted as dry_work counts them, for replay_stream_pos)
                // ((Triforce) tex_warm.h: how light the frame is. Only with the warm-up on: an atomic add on one line from every
                // replay thread, for every draw, is a cost the default path should not pay for a count nothing reads)
                static const bool count_work = texture_warm_on();
                if (count_work) frame_work.fetch_add(1, std::memory_order_relaxed);
                if (!worker) maybe_split(cmd);
            }
        }
        p += h.size;
    }
}

// ---- chunks: a long submission goes to the GPU in parts (RX_VK_CHUNK=<draws and dispatches a part>, unset: the driver's default;
// 0: whole), so the GPU starts on its first part while the rest is recorded. The game waits for its fences within
// the frame: with the whole submission recorded before the GPU saw any of it, its wait was the replay's time plus
// the GPU's. Only the last part signals the submission's timeline value; the parts' slots free with it. ----
Recording* rec_cur = nullptr;
uint64_t rec_cur_value = 0;
int rec_parts = 0;
int64_t part_work = 0;
// ((Triforce, 11-22, REPLAY-14) the count asked for a part's end and the rule holds it for the next plain draw (part_end_wanted);
// the op loop's top is calling maybe_split for that cut (part_end_now); how many cuts were made that way. The replay's thread
bool part_end_wanted = false, part_end_now = false;
int64_t st_split_deferred = 0;
// (a slot is used again once its own submit is done (recording_wait): a submission's parts may outnumber the slots,
// which a wait on the timeline value it signals at its end kept them from. A parallel replay's segments are recorded
// at once, kMaxBatch of them at most: fewer than the slots)
constexpr int kMaxParts = 32;
constexpr int kMaxBatch = 6;   // (three recording threads: more segments only took slots and submits)
/// (Triforce, 11-15) The most segments a command buffer is cut into: kMaxBatch, or RX_VK_PARALLEL_SEGS=<2..12>. With kMaxBatch a
/// smaller RX_VK_PARALLEL_SEG cuts no finer once a command buffer has kMaxBatch segments' worth (the owner's test8: ~750 draws and
/// dispatches each, 4.6 segments of ~160): RX_VK_PARALLEL_SEG=64 gives 6 segments there, 32 the same 6. Up to 12, so that three
/// command buffers' segments and the serial parts stay within the 48 slots a frame or so
int par_seg_most() {
    static const int v = getenv("RX_VK_PARALLEL_SEGS") ? std::clamp(atoi(getenv("RX_VK_PARALLEL_SEGS")), 2, 12) : kMaxBatch;
    return v;
}

bool pass_end_parts_on();   // (Threaded rendering's parts on: below)

/// ((Triforce, 11-22, the performance audit's SYNC-66, after Source B's; barrier_rules.h part_draws) A part's size: RX_VK_CHUNK
/// when it is set, read once; else the RX_VK_LAB_AB knob chunk:<n> in its phases, read at each call, and the driver's default
/// outside them (240 on NVIDIA's driver, VK_DRIVER_ID_NVIDIA_PROPRIETARY, since 11-26, measured; 120 for every other driver,
/// NVK on an NVIDIA card too, until the lab picks). It was a static of maybe_split: no knob could change it in a run. Read only
/// where parts are counted: Threaded rendering's parts end at the game's pass ends outside the knob's phases (pass_end_parts)
int64_t part_draws() {
    static const char* const env = getenv("RX_VK_CHUNK");
    static const int64_t env_value = env ? atoll(env) : 0;
    static const int64_t by_driver = [] {
        const int64_t v = barrier_rules::part_draws_default((uint32_t)dev.driver_id);
        // (with Threaded rendering's parts on, the size printed decides only in the knob's phases, and there only when RX_VK_CHUNK
        // is set: unset, the knob's own number decides in its phases, and the driver's default nowhere)
        const char* const not_in_force =
            !pass_end_parts_on() ? ""
            : env ? "; not in force outside the knob's phases: a part ends where the game ends its render pass (Threaded rendering "
                    "or NVIDIA's driver, RX_VK_PART_PASS_END)"
                  : "; not in force: a part ends where the game ends its render pass (Threaded rendering or NVIDIA's driver, "
                    "RX_VK_PART_PASS_END; the knob's phases are counted)";
        logf("vk: a submission's parts: %lld draws and dispatches each (RX_VK_CHUNK%s%s; 0: whole submissions; this driver's default "
             "%lld; the lab knob chunk:<n> in its phases when the variable is unset)%s",
             (long long)barrier_rules::part_draws(env != nullptr, env_value, v), env ? "=" : " unset", env ? env : "", (long long)v,
             not_in_force);
        return v;
    }();
    return barrier_rules::part_draws(env != nullptr, env_value, lab_ab::value_of("chunk", by_driver));
}

// ((Triforce) Threaded rendering's parts (threaded_rendering.h): where a submission's part ends. A part ends to give the GPU what
// is recorded so far while the rest is replayed, but one that ends inside a render pass ends the pass early: its targets are
// written out and read in again by the next part (or, with RX_VK_SPLIT_BARRIER's carry, waited for behind a barrier), on top of
// the part's barriers, its submit and the next recording's start. A count alone cuts wherever it falls. The game itself ends its
// passes ~150 times a frame (at its barriers, dispatches and copies), and a cut there breaks no pass. So a part ends at the
// first such place once it is RX_VK_PART_MIN (120) draws or dispatches long, and wherever it is at RX_VK_PART_MAX (512), for the
// rare run with none; a submission's first part from RX_VK_PART_FIRST (32): the GPU has nothing of the submission until it ends.
// Measured on a renderer of the same base: in the Market faster than a part every 240 in all of 9 rounds paired (median standing
// +4%, walking +15%, turning +2.5%; walking's 99th percentile 26.8 ms against 36.7, frames over 50 ms 20 against 44), and no
// part ended inside a pass but at the ceiling. On with Threaded rendering and RX_VK_CHUNK unset; RX_VK_PART_PASS_END=1 on any
// run, =0 off (counted parts of part_draws' size). Not with the lab knob chunk:<n> in its phases (part_draws decides there)
// ((Triforce, 11-29, the performance session) and on NVIDIA's driver with Threaded rendering off too (barrier_rules.h
// part_pass_end_default: the GPU idled while a burst was recorded up to the 240-draw cut; measured in docs/development.md's
// RX_VK_PART_PASS_END row). RX_VK_PART_PASS_END=0 there: counted parts every 240, as before
// ((Triforce, 11-29, the performance session) RX_VK_PART_IDLE=<draws> (off unset; the lab's knob partidle:<draws>): a part
// after the first ends from <draws> too, not RX_VK_PART_MIN, once the GPU has done everything sent (the recordings' timeline
// at rec_seq, looked at every 8th draw past <draws>): the first part's rule wherever the GPU waits for the next cut. part_min_now)
struct PassEndParts {
    bool on = false;
    int64_t min = 120, max = 512, first = 32, idle = 0, rb = 0;
    int64_t at_pass_end = 0, ceiling = 0, idle_seen = 0, rb_seen = 0;
};
PassEndParts& pass_end_parts() {
    static PassEndParts p = [] {
        PassEndParts v;
        const char* e = getenv("RX_VK_PART_PASS_END");
        const bool by_default = threaded_on() || barrier_rules::part_pass_end_default((uint32_t)dev.driver_id);
        v.on = e && *e ? atoi(e) != 0 : by_default && !getenv("RX_VK_CHUNK") && !vk_xr_headset();   // ((Triforce VR) none with a headset
        const auto num = [](const char* name, int64_t def) { const char* x = getenv(name); return x && *x ? atoll(x) : def; };
        v.min = std::max<int64_t>(1, num("RX_VK_PART_MIN", 120));
        v.max = std::max<int64_t>(v.min, num("RX_VK_PART_MAX", 512));
        v.first = std::clamp<int64_t>(num("RX_VK_PART_FIRST", 32), 0, v.min);
        v.idle = std::clamp<int64_t>(num("RX_VK_PART_IDLE", 0), 0, v.min);
        // ((Triforce, 11-29, the owner's decision) 32 unset where a readback of a range the CPU only reads waits for the part
        // that copied it (RX_VK_RB_REC_END=3, the default with these parts: rb_rec_end_mode; asked of the switch here, as the
        // mode's own reader asks these parts), so that its wait is shorter; =0, or another mode set, from RX_VK_PART_MIN
        const bool range = ::mkwvk::wb_rec_wait::rec_end_mode(getenv("RX_VK_RB_REC_END"), ::mkwvk::wb_rec_wait::kRecEndRange) ==
                           ::mkwvk::wb_rec_wait::kRecEndRange;
        v.rb = std::clamp<int64_t>(num("RX_VK_PART_RB", range ? 32 : 0), 0, v.min);
        if (v.on && v.rb)
            logf("vk: a submission's parts end from %lld draws and dispatches where the part writes back a page the CPU reads back "
                 "(RX_VK_PART_RB%s; =0: from RX_VK_PART_MIN)", (long long)v.rb,
                 getenv("RX_VK_PART_RB") && *getenv("RX_VK_PART_RB") ? "" : ", the default with RX_VK_RB_REC_END=3");
        if (v.on && v.idle)
            logf("vk: a submission's parts end from %lld draws and dispatches where the GPU has done everything sent "
                 "(RX_VK_PART_IDLE; unset: from RX_VK_PART_MIN)", (long long)v.idle);
        if (v.on)
            logf("vk: a submission's parts end where the game has ended its render pass, from %lld draws and dispatches (the first "
                 "part from %lld), at %lld at the latest (%s; RX_VK_PART_PASS_END=0: counted parts of RX_VK_CHUNK or "
                 "the driver's default, RX_VK_CHUNK=120 the size before)",
                 (long long)v.min, (long long)v.first, (long long)v.max,
                 e && *e ? "RX_VK_PART_PASS_END=1" : threaded_on() ? "Threaded rendering" : "NVIDIA's driver's default since 11-29");
        return v;
    }();
    return p;
}
bool pass_end_parts_on() { return pass_end_parts().on; }
// ((Triforce, 11-29) RX_VK_PART_IDLE: the draws a part after the first needs before it may end at a pass end: RX_VK_PART_MIN, or
// the idle size once the GPU has done everything sent (seen once, kept for the part: the GPU does not get busier until the
// replay submits, which ends the part). The replay's thread, as maybe_split. Its branches here, not in maybe_split: the
// renderer's play profile matches maybe_split by a hash of its control flow, and a call in place of pe.min keeps it
bool part_idle_now = false;
int64_t part_min_now(PassEndParts& pe) {
    const int64_t n = part_work + 1;   // (the count maybe_split compares: ++part_work)
    // ((11-29) RX_VK_PART_RB, the knob partrb: a part that writes back a page the CPU reads back ends from that size, so that
    // the readback's wait (RX_VK_RB_REC_END=3: for the part that copied its range) is shorter. Seen once a part, as below)
    const int64_t rb = lab_ab::value_of("partrb", pe.rb);
    if (rb > 0 && n >= rb && n < pe.min && memory_part_rb_write()) {
        pe.rb_seen += n == rb;
        return rb;
    }
    const int64_t idle = lab_ab::value_of("partidle", pe.idle);
    if (idle <= 0 || n < idle) {
        part_idle_now = false;
        return pe.min;
    }
    if (part_idle_now) return idle;
    if (n >= pe.min || (n & 7) != 0 || !rec_timeline) return pe.min;
    uint64_t done = 0;
    part_idle_now = vkGetSemaphoreCounterValue(dev.device, rec_timeline, &done) == VK_SUCCESS && done >= rec_seq;
    pe.idle_seen += part_idle_now;
    return part_idle_now ? idle : pe.min;
}

// ((Triforce, RX_VK_DRY_SHORT) a short command buffer replay_handle records on the replay thread in place of its dry pass and
// one segment: one segment's worth, and a segment is not split)
thread_local bool split_off = false;
void maybe_split(VkCommandBuffer& cmd) {
    const int64_t every = part_draws();
    if (tail_on()) return;   // ((Triforce) the early tail stays one command buffer, to its recording's end)
    if (split_off) return;
    PassEndParts& pe = pass_end_parts();
    if (pe.on && !part_end_now && lab_ab::value_of("chunk", -1) < 0) {   // ((Triforce) Threaded rendering's parts: above)
        if (part_end_wanted) return;   // (waiting for the next plain draw: RX_VK_SPLIT_BEFORE_DRAW)
        const int64_t need = rec_parts == 0 && pe.first ? pe.first : part_min_now(pe);
        if (!rec_cur || ++part_work < need || rec_parts + 1 >= kMaxParts || dump_on()) return;
        const bool ceiling = part_work >= pe.max;
        if (!ceiling && draw_pass_open()) return;   // (the next place the game ends its pass)
        (ceiling ? pe.ceiling : pe.at_pass_end)++;
        if ((pe.ceiling + pe.at_pass_end) % 20000 == 0)
            logf("vk: a submission's parts ended: %lld where the game had ended its render pass, %lld at %lld draws; the GPU "
                 "seen idle in %lld parts (RX_VK_PART_IDLE, partidle), %lld parts writing back a read-back page (RX_VK_PART_RB, partrb)",
                 (long long)pe.at_pass_end, (long long)pe.ceiling, (long long)pe.max, (long long)pe.idle_seen, (long long)pe.rb_seen);
        if (split_before_draw_on()) {
            part_end_wanted = true;
            return;
        }
    } else if (part_end_now) {   // ((Triforce, 11-22, REPLAY-14) the cut the count asked for, right before a plain draw: the op loop's top)
        part_end_wanted = false;
        if (!rec_cur || rec_parts + 1 >= kMaxParts || dump_on()) return;
        if (st_split_deferred++ % 3600 == 0)
            logf("vk: a submission's parts: %lld ended right before a plain draw so far (RX_VK_SPLIT_BEFORE_DRAW)",
                 (long long)st_split_deferred);
    } else {
        if (part_end_wanted) return;   // (waiting for that draw)
        if (!rec_cur || every <= 0 || ++part_work < every || rec_parts + 1 >= kMaxParts || dump_on()) return;
        if (split_before_draw_on()) {
            part_end_wanted = true;
            return;
        }
    }
    // ((Triforce) RX_VK_SPLIT_BARRIER, barrier_rules.h: a pass open at the split goes on in the next part behind a barrier of the
    // attachments' outputs alone, where nothing else is recorded at the split; otherwise a full barrier at the part's end and the
    // next one's start, as before)
    static const bool in_pass = [] {
        const char* e = getenv("RX_VK_SPLIT_BARRIER");
        const bool every_draw = getenv("RX_VK_BARRIER_EVERY_DRAW") != nullptr;
        const bool v = barrier_rules::split_in_pass(e, dev.props.vendorID, every_draw);
        logf("vk: a submission's parts: %s (RX_VK_SPLIT_BARRIER%s%s; =full: full barriers at every split, =pass: on any card)",
             v ? "a pass open at a split goes on in the next part behind a barrier of its attachments alone"
               : "a full barrier at each part's end and the next one's start",
             e && *e ? "=" : every_draw ? ", RX_VK_BARRIER_EVERY_DRAW" : dev.props.vendorID == 0x10DE ? ", NVIDIA's driver" : ", not NVIDIA's driver",
             e && *e ? e : "");
        return v;
    }();
    // ((Triforce) RX_VK_FALLBACK_OVERLAP: the mesh fallback's draws waiting in a batch go out in this part, before its end (none
    // waiting: nothing; a call, no branch here, for the play profile's match above)
    fallback_batch_flush(cmd);
    const bool open = in_pass && pass_carry_take();
    end_pass(cmd);
    // (the events' held writes before the part's end: its write-backs copy their words to the game's memory. Then no carry: the
    // barrier drained the GPU there all the same)
    const bool held = event_writes_held(cmd);
    event_writes_flush(cmd, "barrier (events' held writes, before the recording's end)");
    // ((Triforce, P4) "recorded" by this thread, into any command buffer, or submitted to the queue by any (cmd_work.h work_between).
    // No parallel replay's argument: its segments are never split (maybe_split runs in the serial replay, never while they record))
    const uint64_t ended = work_between();
    // ((Triforce, 11-22, REPLAY-14) not on Intel without mirrors (barrier_rules.h split_ub_flush): the submission's last part
    // writes them all, as an unsplit submission does; ub_first_of_recording stays at its first, and the overlays cover them)
    if (split_ub_flush_on()) flush_ub_updates(cmd);
    texture_end_recording(cmd);
    memory_end_submission(cmd);
    const bool quiet = work_between() == ended;
    const bool carry = barrier_rules::split_carry(in_pass, open, quiet, held);
    if (!carry) full_barrier(cmd, "barrier (recording end)");
    split_count(in_pass, open, quiet, held, carry);
    submit_recording(*rec_cur, false, 0, true);   // (a part)
    if (split_ub_flush_on()) ub_first_of_recording = ub_updates.size();
    const uint64_t sent = work_between();
    Recording& r = begin_recording(rec_cur_value);
    memory_begin_submission();
    if (barrier_rules::split_start_full(carry, work_between() != sent))
        full_barrier(r.cmd, "barrier (recording start)");
    rec_cur = &r;
    cmd = r.cmd;
    part_work = 0;
    rec_parts++;
    pass_carry_resume(cmd, carry);   // (Triforce: vk_draw.cpp, the pass again with its targets and what its draws did)
    if (carry) split_carried_cmd = cmd;
}

// ---- (Triforce) the early tail: Start next frame early (the Debug tab's Developer row, tail_early=; RX_VK_TAIL_EARLY=1 / 0 over
// it; on by default since options_version 6, the owner's choice). What it is, its rules and why each: tail_early.h. After
// NX2navi's tail_early (runtime/vk_exec.c "the early tail", vk_sync.c, by epicmeme546; aec5e720), reimplemented for this
// replay: NX2navi ends the game's waits on a timeline its
// completion thread follows and writes the results on the CPU; here the game polls its event's word in its own memory, so the
// held words are written on the GPU, in the tail's upload command buffer, ahead of the tail's commands.
// The tail begins at the gameplay upscale's dispatch (vk_draw.cpp upscale_dispatch) recorded on the replay thread: in a serial
// replay, or after a parallel replay's segments (par_up, tail_rest). Its recording is the rest of the submission (the burst's),
// one command buffer to its end: no split (maybe_split), no parallel replay (replay_handle). Not with a frame dump or the bench
// (RX_VK_BENCH: its recordings end in bench_replay). The lazy write-back needs no rule of its own: a page it owes is paid by a
// copy after everything on the queue, the tail too, and the tail writes no page but its uniform updates' (WRITES).
// A tail that ends some other way than at finish_recording (CUT, a safety net: none is known) has its words written at its end,
// in guest memory and in the mirror, as an early tail's are but after its commands (tail_early_record).
// Every 1200 tails a line says how many went early and why the others did not (tail_stats). ----
struct TailState {
    bool on = false;          // (a tail is being recorded: rec)
    bool early = false;       // (judged early: its words go into rec's upload command buffer, tail_early_record)
    Recording* rec = nullptr;
    uint64_t written0 = 0, guest0 = 0, programs0 = 0;   // (the counts when it began: tail_seen)
    tail_early::Held held;
    struct Word { VkBuffer buffer; VkDeviceSize offset; uint32_t v; };
    std::vector<Word> words;   // (each held word's writes, guest memory's and its mirror's, in the order of the signals)
} tl;
tail_early::Stats tl_stats;
thread_local bool tail_here = false;   // (the replay thread records a parallel replay's rest after its segments: tail_rest)

bool tail_wanted() {
    static const bool v = [] {
        const bool bench = getenv("RX_VK_BENCH") != nullptr;
        const bool on = !bench && menu_row_at_start("RX_VK_TAIL_EARLY", "tail_early", true, 6);
        if (on || bench)
            logf("vk: the early tail %s (RX_VK_TAIL_EARLY, the Debug tab's Start next frame early): %s", on ? "on" : "off",
                 on ? "the game's frame wait ends once the scene's write-backs are in its memory, before the upscaler and the interface"
                    : "not with the bench (RX_VK_BENCH)");
        return on;
    }();
    return v;
}
bool tail_on() { return tl.on; }
bool tail_last(uint64_t gpu, uint32_t* v) { return tl.on && tl.held.last(gpu, v); }
/// A signal in the tail: its word held, and the full barrier its write had kept at its place, so that the work after a wait met
/// for it (another queue's, replayed later into the tail) is still after the work before the signal on the GPU
bool tail_hold(VkCommandBuffer cmd, uint64_t gpu, uint32_t v) {
    if (!tl.on) return false;
    end_pass(cmd);
    full_barrier(cmd, "barrier (an event signal in the early tail: its word held)");
    tl.held.add(gpu, v);
    return true;
}
/// What the tail's commands did since it began (tail_early.h Seen), before its recording's own end adds to it
tail_early::Seen tail_seen() {
    tail_early::Seen s;
    uint64_t written = 0, guest = 0;
    memory_bind_counts(&written, &guest);
    s.written = written - tl.written0, s.guest = guest - tl.guest0, s.programs = draw_tail_programs() - tl.programs0;
    return s;
}
/// (at the gameplay upscale's dispatch, before it is recorded) The tail begins here: the recording so far ends as a part does
/// (maybe_split, with full barriers: its uniform updates before this place in the stream, its textures' and its write-backs,
/// to the queue), and the rest goes into a recording of its own
void tail_begin(VkCommandBuffer& cmd) {
    // (the uniform updates before this place: a parallel replay's dry pass listed the rest of the command buffer's already,
    // and this recording's draws read them from ub_limit on)
    const size_t ub_here = rmode == Mode::Worker ? std::min(ub_limit, ub_updates.size()) : ub_updates.size();
    end_pass(cmd);
    event_writes_flush(cmd, "barrier (events' held writes, before the recording's end)");
    flush_ub_updates(cmd, ub_here);
    texture_end_recording(cmd);
    memory_end_submission(cmd);
    full_barrier(cmd, "barrier (recording end)");
    const uint64_t scene_value = rec_cur->value;
    submit_recording(*rec_cur, false, 0, true);   // (a part)
    rb_tail_note(scene_value, false);   // ((Triforce, 11-28) the scene's part, for the readbacks: wb_rec_wait.h scene_seq)
    ub_first_of_recording = ub_here;
    Recording& r = begin_recording(rec_cur_value);
    memory_begin_submission();
    full_barrier(r.cmd, "barrier (recording start)");
    rec_cur = &r;
    cmd = r.cmd;
    part_work = 0;
    rec_parts++;
    tl.on = true, tl.early = false, tl.rec = &r;
    tl.held.clear(), tl.words.clear();
    memory_bind_counts(&tl.written0, &tl.guest0);
    tl.programs0 = draw_tail_programs();
    draw_tail_watch(true);
}
void tail_at_dispatch(VkCommandBuffer& cmd, NvnState& s) {
    if (tl.on || !tail_wanted() || second_eye) return;
    if (rmode == Mode::Worker ? !tail_here : (rmode != Mode::Serial || par_active.load(std::memory_order_relaxed))) return;
    if (!rec_cur || rec_parts + 1 >= kMaxParts || dump_on() || !upscale_dispatch(s)) return;
    tail_begin(cmd);
}
/// (a parallel replay with par_up: the command buffer from the gameplay upscale's dispatch on, recorded on this thread into the
/// recording after the segments, from the state the dry pass had there. Its first command begins the tail)
void tail_rest(VkCommandBuffer& cmd, uint64_t cb, const uint8_t* stop);
void tail_stats() {
    if (tl_stats.tails % 1200) return;
    const tail_early::Stats& t = tl_stats;
    logf("vk: the early tail (1200 tails): %llu went early, %llu of their %llu event signals written before their tail; the rest at "
         "their end, as before: %llu with %s, %llu %s, %llu %s, %llu %s, %llu %s, %llu %s",
         (unsigned long long)t.why[tail_early::EARLY], (unsigned long long)t.moved, (unsigned long long)t.signals,
         (unsigned long long)t.why[tail_early::WRITES], tail_early::why_name(tail_early::WRITES),
         (unsigned long long)t.why[tail_early::GUEST], tail_early::why_name(tail_early::GUEST),
         (unsigned long long)t.why[tail_early::PROGRAMS], tail_early::why_name(tail_early::PROGRAMS),
         (unsigned long long)t.why[tail_early::BAKE], tail_early::why_name(tail_early::BAKE),
         (unsigned long long)t.why[tail_early::EVENT], tail_early::why_name(tail_early::EVENT),
         (unsigned long long)t.why[tail_early::CUT], tail_early::why_name(tail_early::CUT));
    tl_stats = {};
}
/// The held words' buffers for their writes, in guest memory (the pool's import: what the game polls) and in the mirror the
/// replay's own reads would take (a read binding: no write-back, the page owes nothing). False: a word with no pool, or not in
/// whole words (EVENT)
bool tail_words() {
    tl.words.clear();
    for (const tail_early::Signal& g : tl.held.all()) {
        const BufferRef in_guest = gpu_buffer(g.gpu, 4);
        if (!in_guest || (in_guest.offset & 3)) return false;
        const BufferRef mirror = gpu_buffer_bind(g.gpu, 4, false);
        if (mirror && !(mirror.offset & 3) && (mirror.buffer != in_guest.buffer || mirror.offset != in_guest.offset))
            tl.words.push_back({mirror.buffer, mirror.offset, g.v});
        tl.words.push_back({in_guest.buffer, in_guest.offset, g.v});
    }
    return true;
}
/// The held words' writes into cb, one after another as their signals were (a barrier of the transfers between each two), after
/// everything before them (a full barrier), and made visible to the host that polls them
void tail_words_record(VkCommandBuffer cb) {
    full_barrier(cb, "barrier (the early tail's event words: after everything before them)");
    for (size_t i = 0; i < tl.words.size(); i++) {
        if (i) {
            VkMemoryBarrier2 b{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
            b.srcStageMask = b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
            b.srcAccessMask = b.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
            VkDependencyInfo d{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
            d.memoryBarrierCount = 1, d.pMemoryBarriers = &b;
            vkCmdPipelineBarrier2(cb, &d);
        }
        vkCmdUpdateBuffer(cb, tl.words[i].buffer, tl.words[i].offset, 4, &tl.words[i].v);
    }
    VkMemoryBarrier2 b{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    b.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    b.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT | VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT | VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    VkDependencyInfo d{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    d.memoryBarrierCount = 1, d.pMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cb, &d);
}
/// (finish_recording, r the tail's recording, its uniform updates written and its textures' write-back recorded: baked, whether
/// that recorded anything) The tail judged. Early: its words' buffers found, written in r's upload command buffer when it is
/// submitted (tail_early_record). Not: its words written here, at its end, before its write-backs, as their signals wrote them
void tail_end(Recording& r, const tail_early::Seen& seen, bool baked) {
    tl.on = false;
    draw_tail_watch(false);
    tail_early::Seen s = seen;
    s.bake = baked;
    tail_early::Why why = tail_early::verdict(s);
    if (why == tail_early::EARLY && !tail_words()) why = tail_early::EVENT;
    tl_stats.judged(why, tl.held.all().size());
    tail_stats();
    if (why == tail_early::EARLY) {
        tl.early = true;
        rb_tail_note(r.value, true);   // ((Triforce, 11-28) it wrote nothing the game reads: readbacks stop at the scene's part)
        return;
    }
    tl.words.clear();
    for (const tail_early::Signal& g : tl.held.all()) {
        end_pass(r.cmd);
        full_barrier(r.cmd);
        memory_bind_event_write(true);   // (as NOP_SIGNAL_EVENT writes it: written back with the recording's others)
        gpu_write(r.cmd, g.gpu, &g.v, 4);
        memory_bind_event_write(false);
    }
    tl.held.clear();
}
/// (submit_recording, after the recording's uploads are ended: texture_uploads_recorded) An early tail's words into r's upload
/// command buffer, after its uploads and ahead of its commands. True: r's upload command buffer goes to the queue for them.
/// A tail's recording submitted before it was judged (CUT) has them written at the end of its commands instead
bool tail_early_record(Recording& r) {
    if (tl.rec != &r) return false;
    if (tl.on) {   // (CUT, not judged at finish_recording: a safety net)
        tl.on = false;
        draw_tail_watch(false);
        static int told;
        if (told++ < 4) logf("vk: the early tail: a tail's recording was submitted before its end; its event words written after it");
        tl_stats.judged(tail_early::CUT, tl.held.all().size());
        tail_stats();
        if (tail_words()) tail_words_record(r.cmd);
        else
            for (const tail_early::Signal& g : tl.held.all()) guest_cpu_write(g.gpu, &g.v, 4);   // (as gpu_write's own outside the pools)
        tl.held.clear(), tl.words.clear(), tl.rec = nullptr;
        return false;
    }
    tl.rec = nullptr;
    if (!tl.early) return false;
    tl.early = false;
    tail_words_record(texture_upload_last(r.upload));   // ((Triforce) its last piece, where its uploads were cut into pieces)
    tl.held.clear(), tl.words.clear();
    return true;
}

// ---- parallel replay: the threads and a command buffer's segments ----
// (RX_VK_PARALLEL=<threads recording a command buffer, the replay thread one of them>; 0, 1: off, the default. Segments
// recorded out of order left one-frame black scenes in play, 48-93 in a walk through Kakariko against none on the
// replay thread alone, at about the same frame rate here: 36-40 fps against 38-41)
// (hookshot) One cause of those is gone: the dry pass did not mark the targets of a clear (NOP_CLEAR_COLOR in replay()). With
// that, Castle Town's market and eight other places showed no black frame on 3 to 8 threads; the Kakariko walk was not run
// again, so it stays off. On a 9950X3D the replay's wall time in the market goes from 10.9 ms a frame to 7.75 on 3 threads.
// (Triforce) RX_VK_PARALLEL_AUTO=<n> (2 to 8): the parallel replay on <n> threads where it is the faster of the two, measured
// as the game runs. On three threads it is faster where the replay is the frame's limit and slower where the GPU is: at the
// Castle Town save 67.1 fps against 58.8 (RTX 4070 SUPER, 2560 x 1440, windowed), on a tour of Hyrule Field, Kakariko and
// Lake Hylia 59.5 and 61.9 against 64.8 and 66.7 (its recordings done sooner, the game's thread only waits longer for the
// GPU, and the dry pass and the hand-over are not free); the flicker counts of the frame log were the same either way.
// par_tune_present tries the other way for a moment every so often and keeps the one whose frames are shorter.
// RX_VK_PARALLEL=<n> still means always, as before.
// (Triforce) The hidden Debug tab's Replay helper threads row is the same as RX_VK_PARALLEL_AUTO=<n>, for a tester without
// an environment to set; the switches go over it.
// Its first runs as an experiment, off unless asked for (2026-11-11), gained nothing: 54.7 fps against 58.9 standing in Castle Town
// and 60.4 against 61.7 on the tour. The frame time of a scene with a crowd moves by 2 ms within seconds (one trial read 18.59
// and then 16.44 ms for the same way), more than the difference being measured, so the trials decide on noise
// (Triforce) The row's Automatic (replay_threads.h): the thread count this PC gets by its processors and its graphics
// driver, tried as the row's fixed counts are. What the row is unless the options file says otherwise, since the holes an
// audit of this path found were closed (that header lists them, and what is left). One line of the log at the start says
// what was chosen and by what; the tuner's trial lines below say when the threads are in use
int replay_threads_automatic() {
    static const int n = [] {
        VkPhysicalDeviceDriverProperties drv{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
        VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        p2.pNext = &drv;
        if (dev.physical) vkGetPhysicalDeviceProperties2(dev.physical, &p2);
        VendorFacts facts;
        facts.vendor_id = p2.properties.vendorID;
        facts.driver_id = drv.driverID;
        facts.device_type = p2.properties.deviceType;
        facts.driver_info = drv.driverInfo;
        const unsigned logical = cpu_count();
        const bool amd_older = amd_older_compiler(facts);
        const int threads = replay_threads::automatic(logical, amd_older);
        logf("vk: replay helper threads: Automatic gives this PC %d (%u logical processors: %s). %s", threads, logical,
             replay_threads::why(logical, amd_older),
             threads ? "Tried for a moment every so often and kept where frames get shorter (the \"parallel replay, trial\" lines), "
                       "with DLSS or FSR on too (RX_VK_PARALLEL_TEMPORAL=0: not then). Off on the Debug tab, or RX_VK_PARALLEL=0: never"
                     : "The replay thread alone");
        return threads;
    }();
    return n;
}
/// (the log's line at the start for the other ways the count is chosen: a switch, a fixed count of the row, the row's Off)
int par_threads_told(int threads, const char* by) {
    if (threads >= 2) logf("vk: replay helper threads: %d (%s)", threads, by);
    else logf("vk: replay helper threads: none, the replay thread alone (%s)", by);
    return threads;
}
int par_threads_max() {
    static const int n = [] {
        if (const char* e = getenv("RX_VK_PARALLEL")) return par_threads_told(std::clamp(atoi(e), 0, 8), "RX_VK_PARALLEL: always");
        if (const char* e = getenv("RX_VK_PARALLEL_AUTO"))
            return par_threads_told(std::clamp(atoi(e), 0, 8), "RX_VK_PARALLEL_AUTO: where trials find them faster");
        // ((Triforce) Threaded rendering's render thread (threaded_rendering.h): no helper threads, whatever the row says. The
        // design it comes from has none beside its render thread (its segment workers were taken out there: 3-35% slower on every
        // PC measured), the recorder's hand-off by part refuses a parallel replay's segments (vk_recorder.h post_part), and a
        // flash seen with the row On came as a trial switched the helper threads on and off between frames. Either switch
        // above still goes over this. Off: as before)
        if (threaded_render_thread() && async_on())
            return par_threads_told(0, "Threaded rendering: none beside its render thread (RX_VK_PARALLEL_AUTO=<n>: helpers)");
        // (Triforce) the hidden Debug tab's Replay helper threads row, as the options file had it at the start: what
        // RX_VK_PARALLEL_AUTO=<n> does, on 2 to 8 threads (vk_menu.h replay_threads_of), or Automatic's count. Automatic
        // unless the file says otherwise (replay_threads.h kDefaultRow), and either switch above goes over the row,
        // RX_VK_PARALLEL_AUTO=0 too
        if (replay_threads_at_start == replay_threads::kRowAutomatic) return replay_threads_automatic();
        return par_threads_told(replay_threads_of(replay_threads_at_start),
                                "the Debug tab's Replay helper threads row, replay_helper_threads in triforce_options.ini");
    }();
    return n;
}
bool par_auto() {
    static const bool v = !getenv("RX_VK_PARALLEL") && par_threads_max() >= 2;
    return v;
}
bool par_auto_on = false;   // (the replay thread's: the parallel replay is the one in use now)
/// ((Triforce) 11-22) the benchmark's helper-thread test (host/hos_bench.c, HOS_OPT_HELPERS_FORCE): -1 the tuner decides, 0 the
/// replay thread alone, 1 the helper threads in use. Set from the game's thread, applied by par_tune_present at the next present
std::atomic<int> par_forced{-1};
int par_threads() {
    const int n = par_threads_max();
    return par_auto() && !par_auto_on ? 0 : n;
}
/// (Triforce) Whether a temporal upscaler (NVIDIA DLSS, AMD FSR 4 or 3.1) or DLSS's or FSR's frame generation is on (the
/// renderer's own frame generation takes nothing from the draws: vk_framegen.cpp). Their hooks in the draws are told things
/// in the order the draws are recorded and decide by it: the scene's camera is the first draw's into the largest target
/// (temporal_note_scene_draw, fsr3_inputs::note_scene_draw), the engine draws at "the first draw after the scene's last"
/// (temporal_pre_point), and the upscale's dispatch takes the camera noted before it. Recorded on several threads, that
/// order is theirs, not the stream's: so the dry pass tells those hooks in stream order, up to the first draw or dispatch
/// that takes what they noted, and from there the command buffer is recorded in order (stream_order.h, replay_handle)
bool par_temporal_hooks() { return temporal_wanted() || fsr3_inputs::wanted(); }
/// RX_VK_PARALLEL_TEMPORAL=0: as before, such a frame on the replay thread alone
bool par_temporal_on() {
    static const bool v = !getenv("RX_VK_PARALLEL_TEMPORAL") || atoi(getenv("RX_VK_PARALLEL_TEMPORAL")) != 0;
    return v;
}
/// Whether the frame's draws have to be recorded on the replay thread alone, whatever the helper threads' setting: with
/// those hooks on and RX_VK_PARALLEL_TEMPORAL=0. Asked for each command buffer, so the rows take effect as they are changed
bool par_stream_order_only() {
    // ((Triforce, 12-08) and with a Ray tracing row on (vk_rt.h): its parts keep a frame's state in the stream's order (the frame's
    // view from its draws, the mesh draws' captures after the pre-pass draw that made them, the light mask's combine, the lit
    // colour kept at the fog's composite) and are made for one recording thread: the replay thread alone while one is on)
    const bool hooks = par_temporal_hooks();
    const bool only = hooks && !par_temporal_on();
    const bool rays = rt::on();
    const int now = rays ? 3 : only ? 1 : hooks ? 2 : 0;
    static std::atomic<int> told{-1};
    if (par_threads_max() >= 2 && told.exchange(now, std::memory_order_relaxed) != now)
        logf(now == 3 ? "vk: replay helper threads: not used while a Ray tracing row is on: the replay thread alone"
             : now == 1 ? "vk: replay helper threads: not used while DLSS or FSR is on, for upscaling or frame generation "
                          "(RX_VK_PARALLEL_TEMPORAL=0): the replay thread alone"
             : now == 2 ? "vk: replay helper threads: DLSS or FSR is on: the dry pass tells their hooks in stream order, and each "
                          "command buffer from the upscale (or the engine's point before the bloom) on is recorded in order"
                        : "vk: replay helper threads: neither DLSS nor FSR is on: they may be used");
    return only || rays;
}
struct ParPool {
    std::mutex mu;
    std::condition_variable cv, done;
    std::deque<std::function<void()>> jobs;
    int pending = 0;
    bool started = false;
    // (Triforce) jobs.size(), stored with mu held wherever jobs changes: what a helper thread spinning for work reads without
    // mu (par_worker_main). And the helpers' waits for work since the start (the frame statistics' spin line, par_stats_line):
    // those that found a job in the spin, those that went to the condition variable, the time spun
    std::atomic<int> queued{0};
    std::atomic<int64_t> spun{0}, slept{0}, spin_ns{0};
};
ParPool par_pool;
void par_worker_main() {
    SetThreadDescription(GetCurrentThread(), L"mkw_vk replay worker");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    for (;;) {
        std::function<void()> fn;
        // (Triforce, the third performance audit's P6, after NX2navi's rw_main: helper_spin.h) with no job handed over, a spin
        // for one first (RX_VK_HELPER_SPIN_US, 100): the replay's next command buffer in segments often comes that soon, and its
        // segments are then begun without the condition variable's wake. The wait below decides as before
        const bool idle = par_pool.queued.load(std::memory_order_acquire) == 0;
        int64_t spent = 0;
        const bool found = idle && helper_spin::until([] { return par_pool.queued.load(std::memory_order_acquire) > 0; },
                                                      helper_spin::spin_ns(), &spent);
        {
            std::unique_lock lk(par_pool.mu);
            if (idle) {
                par_pool.spin_ns += spent;
                (found && !par_pool.jobs.empty() ? par_pool.spun : par_pool.slept)++;
            }
            par_pool.cv.wait(lk, [] { return !par_pool.jobs.empty(); });
            fn = std::move(par_pool.jobs.front());
            par_pool.jobs.pop_front();
            par_pool.queued.store((int)par_pool.jobs.size(), std::memory_order_relaxed);
        }
        fn();
        std::lock_guard lk(par_pool.mu);
        if (--par_pool.pending == 0) par_pool.done.notify_all();
    }
}

/// A recording slot for a segment a worker records (its command buffer only: uploads go to the shared one)
Recording& begin_segment_recording(uint64_t value) {
    Recording& r = recordings[recording_index];
    recording_index = (recording_index + 1) % kRecordings;
    if (r.value) {
        PROF(PROF_SLOTWAIT);
        const bool ran = recording_wait(r);
        gpu_time_collect(r, ran);
        gprof_collect(r.slot);
    }
    texture_upload_pieces_free(r.pieces);   // ((Triforce) its last use's upload pieces: done with it, or never sent)
    if (occ_live) occ_before_begin(r);   // (Triforce: its counts read and written, RX_VK_OCC_QUERY)
    r.segment = true;   // (Triforce: timed on the GPU: replay_handle's gpu_time_begin once its uploads are begun, the job's gpu_time_end)
    r.seg_unbegun = false;
    vkResetCommandPool(dev.device, r.pool, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(r.cmd, &bi);
    if (occ_live) occ_slot_begin(r);   // (Triforce: its block of occlusion queries reset in it, for the helper thread's draws)
    r.value = value;
    return r;
}

// ---- ((Triforce) RX_VK_SEG_SETUP_PAR=1, off by default: a segment's command buffers begun by the thread that records it ----
// The replay thread took each segment's slot and then reset its two command pools, began its command buffer and its upload one,
// reset its occlusion block in it and wrote their start timestamps, for every segment before any went out (part of the parallel
// replay's "setup", ~0.5 ms a frame at the owner's save). Here it takes the slots in order (the wait for the slot's last use, its
// GPU times and occlusion counts collected, its value and its occlusion serial, which give the order the readers go by), and the
// resets, the begins and the timestamps move to the start of the job, on the thread that records it, before anything goes into
// them. The same commands in the same command buffers: a slot's pools and command buffers are touched only by its job's thread
// from its start to its end, and it is submitted only after its end. A slot never recorded (its segment not reached, or no init
// command buffer) is left unbegun and unsubmitted; its pools are reset when it comes round, as a begun one's are. Only with the
// timestamp pool made (the first recording makes it)
bool seg_setup_par_on() {
    static const bool on = [] {
        const bool v = getenv("RX_VK_SEG_SETUP_PAR") && atoi(getenv("RX_VK_SEG_SETUP_PAR")) != 0;
        if (v) logf("vk: a segment's command buffers begun by the thread recording it (RX_VK_SEG_SETUP_PAR)");
        return v;
    }();
    return on && ts_pool;
}

Recording& begin_segment_slot(uint64_t value) {   // (begin_segment_recording without its command buffer's reset and begin)
    Recording& r = recordings[recording_index];
    recording_index = (recording_index + 1) % kRecordings;
    if (r.value) {
        PROF(PROF_SLOTWAIT);
        const bool ran = recording_wait(r);
        gpu_time_collect(r, ran);
        gprof_collect(r.slot);
    }
    texture_upload_pieces_free(r.pieces);   // ((Triforce) its last use's upload pieces: done with it, or never sent)
    if (occ_live) {
        occ_before_begin(r);
        OccSlot& sl = occ_slots[r.slot];   // (occ_slot_begin's bookkeeping here, in slot order; its reset command in the job)
        if (!occ_host_reset) sl.used = 0;
        sl.serial = occ_serial_next.fetch_add(1, std::memory_order_relaxed) + 1;
        sl.armed = true;
    }
    r.segment = true;
    r.seg_unbegun = true;
    r.value = value;
    return r;
}
/// (the job's first step, on its thread: the slot's command buffers reset and begun, as begin_segment_recording and the
/// setup after it did; nothing when they were begun already)
void segment_begin_here(Recording& r) {
    if (!r.seg_unbegun) return;
    r.seg_unbegun = false;
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkResetCommandPool(dev.device, r.pool, 0);
    vkBeginCommandBuffer(r.cmd, &bi);
    if (occ_live && !occ_host_reset) vkCmdResetQueryPool(r.cmd, occ_pool, (uint32_t)r.slot * kOccPerSlot, kOccPerSlot);
    vkResetCommandPool(dev.device, r.upload_pool, 0);
    vkBeginCommandBuffer(r.upload, &bi);
    gpu_time_begin(r);
}
/// (the draws and dispatches a segment is cut for: RX_VK_PARALLEL_SEG, 160 unless set, 32 at least)
int64_t par_seg_per() {
    static const int64_t per = getenv("RX_VK_PARALLEL_SEG") ? std::max(32, atoi(getenv("RX_VK_PARALLEL_SEG"))) : 160;
    return per;
}
/// (Triforce, 11-15) whether the replay thread records the segment it is to submit next when no helper thread has begun it
/// (replay_handle); RX_VK_PARALLEL_OWN=0: not, it waits for the helper threads as before
bool par_own_on() {
    static const bool v = !getenv("RX_VK_PARALLEL_OWN") || atoi(getenv("RX_VK_PARALLEL_OWN")) != 0;
    return v;
}

// (Triforce) What the parallel replay did, for the frame statistics' line (log_frame_stats, par_stats_line): command buffers
// in segments and on the replay thread alone (and why), segments, tails, and the time in them
// (Triforce, 11-15) and the parts of a command buffer in segments, so that a trial says why its frames were longer or shorter
// (par_tune_present): setup, from the dry pass's end until the threads have their segments (the part before submitted, each
// segment's recordings begun); first, from the command buffer's start until its first segment went to the GPU (the serial
// replay sends its first part after RX_VK_CHUNK draws); wake, from the hand-over until a helper thread began a segment;
// longest, each command buffer's longest segment (beside rec_ns / segments: how even the cut was); submit, the segments'
// vkQueueSubmit2 with its lock; post, the recording after them begun; own, the segments the replay thread recorded itself
struct ParStats {
    std::atomic<int64_t> segmented{0}, alone_off{0}, alone_debug{0}, alone_order{0}, alone_small{0};
    std::atomic<int64_t> segments{0}, tails{0}, work{0}, tail_work{0};
    std::atomic<int64_t> rec_ns{0}, tail_wait_ns{0}, wait_ns{0}, dry_ns{0};
    std::atomic<int64_t> setup_ns{0}, first_ns{0}, wake_ns{0}, wakes{0}, longest_ns{0}, submit_ns{0}, post_ns{0};
    std::atomic<int64_t> own_ns{0}, own{0};
    // ((Triforce) the replay thread's waits for a segment not yet done: those that ended in the spin, those that slept, the
    // time spun: helper_spin.h, replay_handle)
    std::atomic<int64_t> seg_spun{0}, seg_slept{0}, seg_spin_ns{0};
    std::atomic<int64_t> cut_work{0};   // (draws and dispatches in command buffers with two segments' worth or more, either way)
    std::atomic<bool> used{false};   // (since the last present)
};
ParStats par_st;
inline int64_t par_ns(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
}
inline int64_t par_ns_between(std::chrono::steady_clock::time_point t0, std::chrono::steady_clock::time_point t1) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count();
}

struct Segment {
    const uint8_t *p, *end;
    const NvnState* s;
    size_t ub, cond;
    int64_t work = 0;    // (Triforce: the draws and dispatches before it in the command buffer: replay_stream_pos)
    uint64_t cb = 0;     // (the command buffer's replay: stream_cbs)
    bool told = false;   // (its draws' temporal hooks told by the dry pass: not again)
    bool tail = false;   // (from the first draw or dispatch that takes what they noted: after every segment before it)
    stream_order::InOrder* order = nullptr;   // (its command buffer's segments on the threads with a tail: their order)
    size_t index = 0;
};
/// One segment recorded into cmd from the state at its start (any thread: the replay thread's own included). The tail
/// waits for every segment before it, whose draws noted what it takes (the skinned draws, the stored positions).
/// Returns how long the recording took (ns), the tail's wait left out
int64_t record_segment(VkCommandBuffer& cmd, const Segment& g) {
    if (g.tail && g.order) {
        const auto tw = std::chrono::steady_clock::now();
        g.order->wait_before(g.index);
        par_st.tail_wait_ns += par_ns(tw);
    }
    const auto t0 = std::chrono::steady_clock::now();
    rmode = Mode::Worker;
    hooks_told = g.told;
    stream_cb = g.cb, stream_work = g.work;
    NvnState s = *g.s;
    ub_limit = g.ub, cond_at = g.cond;
    ub_gen++;
    // (Triforce, RX_VK_OCC_QUERY: the segment counts samples passed from its own resets on; the replay thread's query, open
    // in the pass a small command buffer's segment goes on in, ends first)
    if (occ_live) occ_segment_edge(cmd);
    full_barrier(cmd);   // (after what the command buffers before it did)
    replay(cmd, s, g.p, g.end);
    end_pass(cmd);
    if (occ_live) occ_segment_edge(cmd);   // (what this thread counted is the segment's: not the next one's, nor the replay's)
    full_barrier(cmd);
    rmode = Mode::Serial;
    hooks_told = false;
    ub_limit = SIZE_MAX;
    const int64_t took = par_ns(t0);
    par_st.rec_ns += took;
    if (g.order) g.order->done(g.index);
    return took;
}

/// (Triforce, 11-15) The frame just presented as the tuner sees it: its time and its parts since the last call (made at every
/// present), from the replay's counters: replay_threads::Frame. ((Triforce, 12-03) Its GPU time the recordings' intervals as one
/// union (gpu_busy.h), as the dynamic resolution's clock reads it: the tuner's rule was set from NVIDIA's logs, where the union
/// is the sum, and AMD's overlapping intervals summed came to about 1.9 times the card's time, which the rule would take for a
/// GPU as slow as the replay and keep the helper threads off. Read at all only since recording_wait answers for the ring's
/// copy: GPU time was 0 from v0.7.1. RX_VK_DYNRES_UNION=0: the sum, as before)
replay_threads::Frame par_frame_now(double ms) {
    int64_t d = 0, sk = 0, di = 0, pl = 0, made = 0, left = 0;
    draw_stats(&d, &sk, &di, &pl);
    barrier_stats(&made, &left);
    const int64_t gpu = ts_dyn_union() ? gpu_busy_ns() : st_gpu_ns + st_gpu_up_ns;
    const int64_t v[15] = {prof_ns[PROF_SUBMIT], gpu, made, d + di, par_st.cut_work,
                           prof_ns[PROF_DRAW] + prof_ns[PROF_DISPATCH], par_st.segmented, par_st.dry_ns, par_st.setup_ns,
                           par_st.rec_ns, par_st.own_ns, par_st.wait_ns, par_st.submit_ns, par_st.first_ns, 0};
    static int64_t l[15];
    double x[15];
    for (int i = 0; i < 15; i++) x[i] = (double)(v[i] - l[i]), l[i] = v[i];
    replay_threads::Frame f;
    f.frame = ms, f.replay = x[0] / 1e6, f.gpu = x[1] / 1e6, f.barriers = x[2], f.draws = x[3], f.cut = x[4], f.op = x[5] / 1e6;
    f.segmented = x[6], f.dry = x[7] / 1e6, f.setup = x[8] / 1e6, f.rec = x[9] / 1e6, f.own = x[10] / 1e6;
    f.waited = (x[11] - x[10] - x[12]) / 1e6, f.submit = x[12] / 1e6, f.first = x[13] / 1e6;
    f.parallel = par_threads() >= 2;
    return f;
}
/// (a trial's line after it: each of its three parts' means)
void par_trial_parts(long long trial, const replay_threads::Part* part) {
    replay_threads::Frame m[3];
    for (int k = 0; k < 3; k++) m[k] = part[k].mean();
    const replay_threads::Frame& p = m[1].parallel ? m[1] : m[0];   // (the helper threads' part)
    logf("vk: parallel replay, trial %lld's parts (ms a frame, %s / %s / %s again): frame %.2f / %.2f / %.2f; the replay thread "
         "%.2f / %.2f / %.2f; the GPU %.2f / %.2f / %.2f; the rest of the frame %.2f / %.2f / %.2f; full barriers %.0f / %.0f / "
         "%.0f; draws and dispatches %.0f / %.0f / %.0f (%.0f / %.0f / %.0f in command buffers to cut). With the helper threads: "
         "%.1f command buffers in segments, dry pass %.2f, setup %.2f, recording %.2f on all threads (%.2f of it by the replay "
         "thread), the replay thread waited %.2f, submits %.2f, the first segment to the GPU %.2f ms after its command buffer began",
         trial, m[0].parallel ? "parallel" : "serial", m[1].parallel ? "parallel" : "serial", m[2].parallel ? "parallel" : "serial",
         m[0].frame, m[1].frame, m[2].frame, m[0].replay, m[1].replay, m[2].replay, m[0].gpu, m[1].gpu, m[2].gpu,
         m[0].frame - m[0].replay, m[1].frame - m[1].replay, m[2].frame - m[2].replay, m[0].barriers, m[1].barriers, m[2].barriers,
         m[0].draws, m[1].draws, m[2].draws, m[0].cut, m[1].cut, m[2].cut, p.segmented, p.dry, p.setup, p.rec, p.own, p.waited,
         p.submit, p.first);
}
/// (Triforce, 11-15) RX_VK_PARALLEL_RULE=0: the trials alone decide, as before (replay_threads.h rule)
bool par_rule_on() {
    static const bool v = !getenv("RX_VK_PARALLEL_RULE") || atoi(getenv("RX_VK_PARALLEL_RULE")) != 0;
    return v;
}
/// (Triforce, 11-16) RX_VK_PARALLEL_BACKOFF=0: a trial every 1,800 presents after one that kept the way, each as long as the
/// first, as before (replay_threads.h Tuner, the back-off)
bool par_backoff_on() {
    static const bool v = !getenv("RX_VK_PARALLEL_BACKOFF") || atoi(getenv("RX_VK_PARALLEL_BACKOFF")) != 0;
    return v;
}
/// (Triforce, 11-22) RX_VK_TUNER_SETTLED=0: the rule judges every window and a trial the scene moved under decides, as before
/// (replay_threads.h Tuner, settled)
bool par_settled_on() {
    static const bool v = !getenv("RX_VK_TUNER_SETTLED") || atoi(getenv("RX_VK_TUNER_SETTLED")) != 0;
    return v;
}
/// At each present (the replay thread): the tuner, replay_threads::Tuner (its trials as they were here, and the rule that turns
/// the helper threads on without a trial where they plainly pay, or spares a trial where they cannot). Each counted frame's
/// parts are summed beside its time (par_frame_now), and a trial's line is followed by one with them (par_trial_parts)
void par_tune_present() {
    if (!par_auto()) return;
    static auto last = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(now - last).count();
    last = now;
    const replay_threads::Frame fr = par_frame_now(ms);
    // ((Triforce) 11-22) the benchmark's helper-thread test holds the way: the tuner is not told these frames (its windows
    // and trials go on from where they were once it decides again)
    if (const int forced = par_forced.load(std::memory_order_relaxed); forced >= 0) {
        if (par_auto_on != (forced == 1))
            logf("vk: parallel replay: the benchmark's helper-thread test has the %s", forced == 1 ? "helper threads in use"
                                                                                               : "replay thread alone");
        par_auto_on = forced == 1;
        return;
    }
    static replay_threads::Tuner tuner = [] {
        replay_threads::Tuner t;
        t.use_rule = par_rule_on();
        t.backoff = par_backoff_on();
        t.settled = par_settled_on();
        t.threads = par_threads_max() + (par_own_on() ? 1 : 0);   // (the replay thread records segments too: replay_handle)
        return t;
    }();
    // (both ways are the replay thread alone with DLSS or FSR and RX_VK_PARALLEL_TEMPORAL=0: no trial and no rule until that ends)
    const replay_threads::Tuner::Step s = tuner.step(fr, par_auto_on, par_stream_order_only());
    if (s.flip) par_auto_on = !par_auto_on;
    if (s.ruled && s.rule_new) {
        const replay_threads::Frame& w = s.window;
        const replay_threads::Verdict& v = s.verdict;
        static int told;
        if (told++ < 40 || s.flip)
            logf("vk: parallel replay, the rule at present %lld: %s (a frame of %.2f ms on the replay thread alone: the replay "
                 "thread %.2f, %.0f%% of it, the GPU %.2f; %.0f of its %.0f draws and dispatches in command buffers to cut, %.2f us "
                 "each: %d threads would take %.2f ms off the replay thread, and the frame %.2f ms at most): %s",
                 (long long)tuner.frames(), s.flip ? "the helper threads on, without a trial"
                 : s.on_waits ? "the helper threads on once the scene has held three windows (Triforce, 11-23)"
                 : v.kind == replay_threads::Verdict::kOff ? "no trial while this holds" : "the trials decide",
                 w.frame, w.replay, 100.0 * v.share, w.gpu, w.cut, w.draws, w.draws > 0 ? 1000.0 * w.op / w.draws : 0.0,
                 tuner.threads, v.saved, v.gain, v.why);
    }
    // (Triforce, 11-16: with the back-off the trials are few, so each one is logged, and says whether it was a short one and
    // when the next may come)
    if (s.trial && (s.better || s.trials <= 8 || s.trials % 20 == 0 || tuner.backoff)) {
        char more[200] = "";
        if (s.unsettled)   // (Triforce, 11-22: settled)
            snprintf(more, sizeof more, "; the scene changed under it: nothing decided, the next trial once it settles");
        else if (s.recheck)
            snprintf(more, sizeof more, "; a short trial (%d frames the other way) found it shorter: a full trial follows",
                     replay_threads::Tuner::kTakeShort);
        else if (tuner.backoff)
            snprintf(more, sizeof more, "; %sthe next trial in %lld presents at the earliest, sooner if the scene changes",
                     s.short_trial ? "a short trial; " : "", (long long)(s.next - tuner.frames()));
        logf("vk: parallel replay, trial %lld: %s %.2f ms a frame, the other way %.2f, %s again %.2f: %s (%lld changes so far)%s",
             (long long)s.trials, par_auto_on != s.better ? "parallel" : "serial", s.a, s.b,
             par_auto_on != s.better ? "parallel" : "serial", s.c,
             s.better ? (par_auto_on ? "parallel from now on" : "serial from now on")
                      : s.unsettled ? "as it was, not judged" : (s.ok ? "as it was" : "not measured (a load)"),
             (long long)s.changes, more);
        par_trial_parts((long long)s.trials, s.parts);
    }
    if (s.withdrawn) {   // ((Triforce) 11-22: settled, the rule's "on" held against its scene)
        static int told;
        if (told++ < 40)
            logf("vk: parallel replay, the rule's \"on\" withdrawn at present %lld: its scene changed (%.0f draws a frame, the replay "
                 "thread %.2f ms, the GPU %.2f, against %.0f, %.2f and %.2f with the helper threads first on): the replay thread "
                 "alone, the rule judges the new scene", (long long)tuner.frames(), s.window.draws, s.window.replay, s.window.gpu,
                 s.ref.draws, s.ref.replay, s.ref.gpu);
    }
    if (s.settle) {   // (Triforce, 11-22: after a trial the scene moved under)
        static int told;
        if (told++ < 40)
            logf("vk: parallel replay, the scene settled at present %lld: the next trial at present %lld at the earliest",
                 (long long)tuner.frames(), (long long)s.next);
    }
    if (s.scene) {   // (Triforce, 11-16: the back-off's early trial)
        static int told;
        if (told++ < 40)
            logf("vk: parallel replay, the scene changed at present %lld (its draws, or the replay thread's or the GPU's time): the "
                 "next trial at present %lld at the earliest", (long long)tuner.frames(), (long long)s.next);
    }
}

/// Ends the process at once with this code, and nothing else: on Windows TerminateProcess, not _Exit. In the C runtime
/// _Exit is ExitProcess, which stops the other threads wherever they are and then runs every library's detach on this
/// thread: an upscaler's or a driver's detach that faults there turned a fatal error's end into a crash report of its
/// own, after the lines that said what had happened, and one that waits held the process open with its window. The
/// caller has written its lines out first (host->log_flush, fflush): nothing is flushed here. After NX2navi's
/// plat_terminate. tests/test_device_lost_exit.py
[[noreturn]] void end_process(int code) {
#ifdef _WIN32
    TerminateProcess(GetCurrentProcess(), (UINT)code);
#endif
    std::_Exit(code);
}
// (the recorder thread's fatal end the same way: vk_recorder.h has no windows.h)
const bool rec_end_hook = (::mkwvk::rec::g_end_process_hook = [](int code) { end_process(code); }, true);

/// The replay cannot go on: logged, the host's queued log written out (as hos_fatal does: a device lost's report is many
/// lines, and the queue went with the process), written to stderr and the process ended (exit code 3). For a parallel
/// replay's init command buffer that could not be ended: images already made and published lost their first layout
/// change, and any later submission may use them
[[noreturn]] void replay_fatal(const char* why) {
    logf("vk: FATAL: %s", why);
    if (host && host->log_flush) host->log_flush();
    std::fprintf(stderr, "vk: FATAL: %s\n", why);
    std::fflush(stderr);
    end_process(3);
}
std::recursive_mutex par_mu;
uint64_t par_seq = 0;   // (the parallel replay's segments' order, across submissions: texture_set_segment; replay_handle and its early path)

// ---- RX_VK_SEG_EARLY (default off; =1: on. Measured 11-20 at the owner's Market spot, 3 helper threads: 79.0 -> 70.9 fps, the replay
// thread then records the last segment only after the pass, where the old path has it record one beside the helpers from the start): a big command buffer's segments handed to the
// helper threads while its dry pass still runs. Its draws and dispatches are counted first by the ops' headers (count_work: a walk,
// no replay), its boundaries planned from that count, and each segment goes out as the dry pass passes its end; the replay thread
// records the last one once the pass is over. The dry pass of a big command buffer (~0.5 ms each, three a frame at the Market) was
// time every helper waited for. With the temporal hooks on (a told tail found by the dry pass), the old path. The early tail's
// upscale dispatch (par_up) ends the handing out where the dry pass meets it: the open segment ends there, the rest is recorded
// after the segments, as before. texture_reupload_early (the CPU-rewritten textures' uploads moved into the recording before the
// segments) needs the whole pass's marks: not on this path, those uploads are the segments' own ----
bool seg_early_on() {
    static const bool v = [] {
        const char* e = getenv("RX_VK_SEG_EARLY");
        const bool on = e && atoi(e) != 0;   // (off by default: measured slower on this engine, 79.0 -> 70.9 fps at the owner's spot)
        logf("vk: parallel replay: big command buffers' segments handed out %s (RX_VK_SEG_EARLY=%d)",
             on ? "while their dry pass runs" : "after their dry pass", on ? 1 : 0);
        return on;
    }();
    return v;
}
/// The draws and dispatches of a command buffer's stream from h to its end, by the ops' headers alone (as the dry pass counts them)
int64_t count_work(const uint8_t* p) {
    int64_t n = 0;
    for (;;) {
        nvn_op_hdr h;
        std::memcpy(&h, p, sizeof h);
        if (h.op == NOP_END || h.size < sizeof h) return n;
        n += h.op == NOP_DRAW || h.op == NOP_DRAW_IDX || h.op == NOP_DRAW_INDIRECT || h.op == NOP_DRAW_MESH || h.op == NOP_DISPATCH ||
             h.op == NOP_DISPATCH_INDIRECT;
        p += h.size;
    }
}
// (the early tail's cut, par_up, where the dry pass found it the last time, by the command buffer's count of draws and dispatches: the
// segments are planned over the part before it, which is all they cover; the replay thread's only)
std::unordered_map<int64_t, int64_t> early_until;
const uint8_t* replay_handle_early(VkCommandBuffer& cmd, const uint8_t* h, bool may_stop, uint64_t cb, int threads, int nplan,
                                   const int64_t* plan, int64_t counted, ::mkwvk::segment_plan::Profile* prof,
                                   int64_t* reached) {
    NvnState& state = *cur_state;
    const auto t_dry0 = std::chrono::steady_clock::now();
    const size_t ub0 = ub_updates.size();
    par_points.clear(), par_conds_reset(), dry_work = 0, dry_point_wanted = false;
    dry_marks_begin();
    dry_tail_find = false, par_tail_at = false;
    if (occ_live) occ_serial_give_up(cmd), occ_dry_cb = cb;   // (as replay_handle: the segments count from their own resets)
    dry_up_find = tail_wanted(), par_up_at = false;           // (the early tail: par_up)
    // what came before, with the mirrors' syncs in its uploads (ahead of every segment); submitted after the dry pass, whose own
    // uploads it takes too, and before any segment
    Recording& r = *rec_cur;
    end_pass(r.cmd);
    full_barrier(r.cmd);
    texture_reupload_early();   // (the textures the CPU keeps rewriting: their uploads in r's, not a segment's under the lock; par_active off)
    memory_sync_mirrors_before_segments();
    const auto t_set0 = std::chrono::steady_clock::now();
    uint64_t& seq = par_seq;   // (the segments' order, across submissions and both paths: a recording's uploads precede it)
    const uint64_t base = ++seq;
    seq += (uint64_t)nplan;
    memory_rb_segments_begin(base, (uint64_t)nplan);
    struct Job {
        Recording* r;
        Segment g;
        NvnState s;   // (its starting state: the dry pass's points move as it goes on)
        uint64_t order;
        int index = 0;
        std::atomic<bool> done{false};
        std::atomic<bool> taken{false};
        bool uploads = false;
        int inits = 0;
        int64_t rec = 0;
        std::chrono::steady_clock::time_point handed;
    };
    std::vector<std::unique_ptr<Job>> jobs;
    for (int k = 0; k < nplan; k++) {
        auto j = std::make_unique<Job>();
        if (seg_setup_par_on()) {   // ((Triforce) RX_VK_SEG_SETUP_PAR: begun by its job, run_job)
            j->r = &begin_segment_slot(rec_cur_value);
        } else {
            j->r = &begin_segment_recording(rec_cur_value);
            VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            vkResetCommandPool(dev.device, j->r->upload_pool, 0);
            vkBeginCommandBuffer(j->r->upload, &bi);
            gpu_time_begin(*j->r);
        }
        j->order = base + (uint64_t)k;
        j->index = k;
        jobs.push_back(std::move(j));
    }
    std::vector<VkCommandBuffer> inits;
    {
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        for (auto& jp : jobs)
            if (jp->r->init && vkResetCommandPool(dev.device, jp->r->init_pool, 0) == VK_SUCCESS &&
                vkBeginCommandBuffer(jp->r->init, &bi) == VK_SUCCESS)
                inits.push_back(jp->r->init);
            else
                break;
    }
    const bool early = inits.size() == jobs.size();   // (else: no segment, the dry pass then the whole here, below)
    if (early) {
        texture_segments_begin(inits.data(), inits.size());
        if (!par_pool.started) {
            par_pool.started = true;
            for (int i = 0; i < threads; i++) ::mkwvk::cxx_escape::spawn_needed("replay helper", par_worker_main);
            logf("vk: parallel replay: big command buffers recorded on %d threads in segments of ~%lld draws and dispatches",
                 threads, (long long)par_seg_per());
        }
    }
    par_st.setup_ns += par_ns(t_set0);
    std::condition_variable seg_cv;
    std::mutex seg_mu;
    const auto run_job = [&seg_cv, &seg_mu](Job* j) {   // (as replay_handle's)
        texture_set_segment(j->order);
        texture_segment_worker(j->index);
        segment_begin_here(*j->r);   // ((Triforce) RX_VK_SEG_SETUP_PAR: its command buffers begun here, on its thread)
        texture_begin_recording(j->r->upload, j->r->value);
        draw_begin_recording(j->r->slot, j->r->cmd, j->r->value);
        VkCommandBuffer c = j->r->cmd;
        j->rec = record_segment(c, j->g);
        j->uploads = texture_uploads_recorded();
        j->inits = texture_segment_end(j->index);
        texture_segment_worker(-1);
        gpu_time_end(*j->r, j->uploads);
        occ_copy_slot(*j->r);   // ((Triforce) RX_VK_OCC_COPY)
        memory_segment_early_wb(c, j->order, occ_live && rec_timeline);   // ((Triforce, 11-26) RX_VK_EARLY_WB)
        draw_end_recording(c);   // ((Triforce, 12-05) its depth images home: depth_layouts.h)
        host_read_barrier(c);
        vkEndCommandBuffer(j->r->upload);
        vkEndCommandBuffer(j->r->cmd);
        {
            std::lock_guard l(seg_mu);
            j->done = true;
        }
        seg_cv.notify_all();
    };
    // the dry pass, handing segments out as it passes their planned ends
    size_t open = 0;   // (the segment whose end is looked for)
    jobs[0]->s = state;
    jobs[0]->g = {h, nullptr, &jobs[0]->s, ub0, 0, 0, cb, false};
    SegEarlyHook hook;
    hook.wants = [&](int64_t work, const uint8_t* at) {
        return early && !par_up_at && (int)open + 1 < nplan && work >= plan[open] && at != jobs[open]->g.p;
    };
    hook.on_point = [&](const ParPoint& q) {
        if (!hook.wants(q.work, q.p)) return;
        Job* j = jobs[open].get();
        j->g.end = q.p;
        j->handed = std::chrono::steady_clock::now();
        {
            std::lock_guard lk(par_pool.mu);
            par_pool.jobs.push_back([j, &run_job] {
                if (j->taken.exchange(true)) return;   // (the replay thread has it)
                par_st.wake_ns += par_ns(j->handed), par_st.wakes++;
                run_job(j);
            });
            par_pool.pending++;
            par_pool.queued.store((int)par_pool.jobs.size(), std::memory_order_release);
        }
        par_pool.cv.notify_one();
        Job* n = jobs[++open].get();
        n->s = q.s;
        n->g = {q.p, nullptr, &n->s, q.ub, q.cond, q.work, cb, false};
    };
    const int64_t wait0 = par_lock_wait_ns.load(), locks0 = par_locks.load();
    if (early) {
        ::mkwvk::rec::segments_begin();   // (the recorder's ring run before any segment records directly: as replay_handle)
        par_active = true;                // (the dry pass's texture paths and marks take ParLock from here on)
        ub_growing.store(true, std::memory_order_release);
        seg_early_hook = &hook;
    }
    rmode = Mode::Dry;
    VkCommandBuffer none = cmd;
    suspend_ok = may_stop;
    replay(none, state, h);
    suspend_ok = false;
    rmode = Mode::Serial;
    seg_early_hook = nullptr;
    dry_tail_find = false;
    dry_up_find = false;
    ub_growing.store(false, std::memory_order_release);   // (nothing is appended from here on)
    const uint8_t* const stop = suspend_at;
    const bool up = par_up_at;
    const int64_t total = dry_work;
    par_st.dry_ns += par_ns(t_dry0);
    if (reached) *reached = up ? par_up.work : total;   // ((Triforce) for the next frame's plan of this place: replay_handle)
    par_st.work += total;
    if (total >= 2 * par_seg_per()) par_st.cut_work += total;
    static double dry_ms, seg_ms, segs_n, early_n, plan_n, total_n, tail_cut_n;
    plan_n += nplan, total_n += (double)total, tail_cut_n += up ? 1 : 0;
    {   // (a look at the first plans: where the boundaries were wanted and where the dry pass went)
        static int looked;
        if (looked < 12 && nplan >= 2 && ++looked) {
            char b[256];
            int o = 0;
            for (int k = 0; k + 1 < nplan && o < 200; k++) o += snprintf(b + o, sizeof b - o, " %lld", (long long)plan[k]);
            logf("vk: early plan: %d segments, targets%s; counted %lld, dry pass reached %lld (up %d at %lld), handed out %zu", nplan, b,
                 (long long)counted, (long long)total, (int)up, (long long)(up ? par_up.work : 0), open);
        }
    }
    static int64_t timed, whole_n;
    dry_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_dry0).count();
    if (up) {   // (the next time this command buffer comes, its segments are planned over the part before the cut)
        if (early_until.size() > 256) early_until.clear();
        early_until[counted] = par_up.work;
    } else {
        early_until.erase(counted);
    }
    const size_t used = open + 1;
    if (early)
        for (size_t k = used; k < jobs.size(); k++) texture_segment_end((int)k);   // (never reached: their init command buffers ended)
    if (used < 2 || !early) {   // (no boundary reached, or no init command buffer: the whole command buffer here, into r)
        if (early) {
            texture_segment_end(0);
            par_active = false;
            texture_segments_begin(nullptr, 0);
        }
        whole_n++, par_st.alone_small++;
        Segment whole = jobs[0]->g;
        whole.end = up ? par_up.p : stop;
        record_segment(cmd, whole);
        if (up) tail_rest(cmd, cb, stop);
        return stop;
    }
    Job* last = jobs[open].get();
    last->g.end = up ? par_up.p : stop;
    par_st.segmented++, par_st.segments += (int64_t)used, par_st.used = true;
    submit_recording(r, false, 0, true);   // (a part: what came before and the dry pass's uploads, ahead of every segment)
    const auto t_seg0 = std::chrono::steady_clock::now();
    bool init_lost = false;
    for (size_t k = 0; k < used; k++) {   // (in order, each as soon as it is done)
        Job* j = jobs[k].get();
        // (the next segment to submit, which no helper has begun: recorded here; the last one always is, never handed out)
        if (!init_lost && (k + 1 == used || par_own_on()) && !j->taken.exchange(true)) {
            const auto t_own = std::chrono::steady_clock::now();
            run_job(j);
            par_st.own_ns += par_ns(t_own), par_st.own++;
        }
        if (!j->done.load()) {
            int64_t spent = 0;
            const bool ended = helper_spin::until([j] { return j->done.load(std::memory_order_acquire); }, helper_spin::spin_ns(),
                                                  &spent);
            par_st.seg_spin_ns += spent;
            (ended ? par_st.seg_spun : par_st.seg_slept)++;
        }
        {
            std::unique_lock l(seg_mu);
            seg_cv.wait(l, [j] { return j->done.load(); });
        }
        if (j->inits < 0) init_lost = true;
        if (init_lost) continue;
        draw_flush_recording(j->r->slot);
        VkCommandBufferSubmitInfo cbi[3]{{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO}, {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO},
                                         {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO}};
        uint32_t n = 0;
        // ((Triforce) the pieces its init and its upload command buffers went on in, vk_texture.h UploadPiece: then each of the
        // two and its pieces alone, in the same order, and its commands after them)
        std::vector<VkCommandBuffer> alone;
        {
            const size_t a = j->r->pieces.size();
            texture_upload_pieces(j->r->init, j->r->pieces);
            const size_t b = j->r->pieces.size();
            texture_upload_pieces(j->r->upload, j->r->pieces);
            if (j->r->pieces.size() != a) {
                pieces_alone(alone, j->inits > 0 ? j->r->init : VK_NULL_HANDLE, j->r->pieces, a, b);
                pieces_alone(alone, j->uploads ? j->r->upload : VK_NULL_HANDLE, j->r->pieces, b, j->r->pieces.size());
            }
        }
        if (alone.empty() && j->inits > 0) cbi[n++].commandBuffer = j->r->init;
        if (alone.empty() && j->uploads) cbi[n++].commandBuffer = j->r->upload;
        cbi[n++].commandBuffer = j->r->cmd;
        VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
        si.commandBufferInfoCount = n;
        si.pCommandBufferInfos = cbi;
        VkSemaphoreSubmitInfo occ_sig{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};   // (RX_VK_OCC_QUERY: as replay_handle's)
        uint64_t occ_seq = 0;
        if (occ_live && rec_timeline) {
            occ_seq = ++rec_seq;
            occ_sig.semaphore = rec_timeline, occ_sig.value = occ_seq, occ_sig.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            si.signalSemaphoreInfoCount = 1, si.pSignalSemaphoreInfos = &occ_sig;
        }
        struct OccSeal {
            Recording& rec;
            uint64_t at;
            ~OccSeal() {
                if (occ_live && rec.submitted) occ_seal(rec, at);
            }
        } occ_sealed{*j->r, occ_seq};
        const auto t_sub = std::chrono::steady_clock::now();
        std::lock_guard lk(dev.present_mu);
        queue_flush_locked();
        if (!alone.empty()) submit_alone_locked(alone.data(), alone.size());   // ((Triforce) above)
        VkSemaphoreSubmitInfo bind_wait;
        if (memory_mirror_bind_wait(&bind_wait)) si.waitSemaphoreInfoCount = 1, si.pWaitSemaphoreInfos = &bind_wait;
        si.pNext = reflex_submit_id(si.pNext);   // ((Triforce) 11-24, NVIDIA Reflex: the game frame this work belongs to)
        VkResult res = vkQueueSubmit2(dev.queue, 1, &si, j->r->fence);
        if (res != VK_SUCCESS) res = submit_again(res, si, j->r->fence);   // (refused for want of memory: made again, submit_retry.h)
        par_st.submit_ns += par_ns(t_sub);
        if (j->index == 0) par_st.first_ns += par_ns(t_dry0);
        j->r->submitted = res == VK_SUCCESS;
        memory_segment_early_submitted(j->order, j->r->submitted ? occ_seq : 0);   // ((Triforce, 11-26) RX_VK_EARLY_WB)
        if (res != VK_SUCCESS) logf("vk: segment submit %llu failed (%d)", (unsigned long long)j->r->value, (int)res);
        if (res == VK_ERROR_DEVICE_LOST) device_lost();
    }
    {
        std::unique_lock lk(par_pool.mu);
        par_pool.done.wait(lk, [] { return par_pool.pending == 0; });
    }
    if (init_lost)
        replay_fatal("a parallel replay segment's init command buffer could not be ended: new images lost their first layout "
                     "change, and the work after it may use them");
    par_active = false;
    texture_segments_begin(nullptr, 0);
    {
        int64_t longest = 0;
        for (size_t k = 0; k < used; k++) longest = std::max(longest, jobs[k]->rec);
        par_st.longest_ns += longest;
    }
    // ((Triforce) what each segment took over its part of the command buffer, for the next frame's boundaries: segment_plan.h)
    if (prof && used >= 2 && used <= 16) {
        const double span = (double)std::max<int64_t>(1, up ? par_up.work : total);
        double from[16], to[16], ms[16];
        for (size_t k = 0; k < used; k++) {
            from[k] = (double)jobs[k]->g.work / span;
            to[k] = k + 1 < used ? (double)jobs[k + 1]->g.work / span : 1.0;
            ms[k] = (double)jobs[k]->rec / 1e6;
        }
        ::mkwvk::segment_plan::profile_add(*prof, from, to, ms, used, 0.25);
    }
    seg_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_seg0).count();
    par_st.wait_ns += par_ns(t_seg0);
    segs_n += (double)used, early_n += (double)(used - 1);
    static double wait_ms, locks_n;
    wait_ms += (par_lock_wait_ns.load() - wait0) / 1e6, locks_n += (double)(par_locks.load() - locks0);
    if (++timed % 240 == 0) {
        logf("vk: parallel replay, early segments (RX_VK_SEG_EARLY), a command buffer: dry pass %.2f ms (segments out during it %.1f), "
             "segments after it %.2f ms (%.1f of them), lock taken %.0f times, waited for %.2f ms (all threads); %lld recorded whole; planned %.1f segments over %.0f draws and dispatches, %.0f of 240 cut at the early tail",
             dry_ms / 240, early_n / 240, seg_ms / 240, segs_n / 240, locks_n / 240, wait_ms / 240, (long long)whole_n, plan_n / 240, total_n / 240, tail_cut_n);
        dry_ms = seg_ms = segs_n = early_n = wait_ms = locks_n = 0;
        plan_n = total_n = tail_cut_n = 0;
    }
    // what follows, after them all (as replay_handle)
    const auto t_post = std::chrono::steady_clock::now();
    texture_set_segment(++seq);
    Recording& nr = begin_recording(rec_cur_value);
    memory_table_segments_end();
    full_barrier(nr.cmd);
    rec_cur = &nr;
    cmd = nr.cmd;
    rec_parts += (int)used + 1;
    par_st.post_ns += par_ns(t_post);
    if (up) tail_rest(cmd, cb, stop);
    return stop;
}

/// A command buffer of the submission from h (its start, or where it stopped at a wait): on the replay thread alone
/// (RX_VK_PARALLEL off, a small one, dumps and profiles), or its dry pass there and its segments on the threads.
/// may_stop: up to a wait not met, which it returns (null: the command buffer done)
/// ((Triforce VR) RX_VK_XR_DOUBLE=<cm>, stage 1 of Accurate stereo's double render, a test on the screen: every other second
/// each command buffer is walked once more right after itself (replay_handle), from the state it began with, without its
/// memory and synchronisation side effects (second_eye), every binding of the scene camera's buffer a copy with the camera
/// moved <cm> to its right (xr_eye): the picture presented is then the moved one's, so the view jumps sideways once a
/// second. Here: this frame's moved camera, false when there is none (the test off, the other second, no camera yet)
bool xr_double_prepare() {
    if (const float vr = vk_xr_accurate_shift(); vr > 0.0f) {   // (VR's Stereo Accurate: every frame, the right eye)
        xr_eye.d = vr;
        return xr_eye.w != 0;
    }
    static const float cm = getenv("RX_VK_XR_DOUBLE") ? (float)atof(getenv("RX_VK_XR_DOUBLE")) : 0.0f;
    if (cm == 0.0f) return false;
    static uint64_t asked, no_cam, no_read, told_at;
    asked++;
    if (asked - told_at >= 20000) {
        told_at = asked;
        logf("vk: xr double: asked %llu times; no camera %llu, camera unreadable %llu", (unsigned long long)asked,
             (unsigned long long)no_cam, (unsigned long long)no_read);
    }
    if ((texture_frame_no() / 60) % 2 == 0) return false;
    if (!xr_eye.w) return no_cam++, false;
    xr_eye.d = cm / 100.0f;   // (metres: the game's units)
    return true;
}

const uint8_t* replay_handle(VkCommandBuffer& cmd, const uint8_t* h, bool may_stop = false) {
    const int threads = par_threads();
    NvnState& state = *cur_state;
    suspend_at = nullptr;
    const uint64_t cb = ++stream_cbs;   // (Triforce: this command buffer's place, for replay_stream_pos)
    // ((Triforce) its place among this frame's command buffers on this thread, up to 63: the early segments' profile, segment_plan.h)
    thread_local uint64_t cbf_frame = ~0ull;
    thread_local int cbf_ord = 0;
    if (texture_frame_no() != cbf_frame) cbf_frame = texture_frame_no(), cbf_ord = 0;
    const int cb_in_frame = std::min(cbf_ord++, 63);
    thread_local int64_t cb_reached[64] = {};   // (how far the dry pass of each place went last time: the early plan's total)
    // (Triforce: and with the temporal hooks on, one that starts with the engine's work pending from the one before (the
    // engine drew before the bloom, the upscale's dispatch still to come) on the replay thread alone too: the dry pass's
    // telling ends at the first draw or dispatch that takes what they noted, which such a command buffer may not have)
    const bool hooks = threads >= 2 && par_temporal_hooks();
    const bool debug = dump_on() || gprof_on() || probe_serial();
    // ((Triforce) and in the early tail, which stays one command buffer: tail_on)
    // ((Triforce VR) and while VR runs: its hooks at the gameplay upscale (vk_draw.cpp xr_before_upscale) take the scene's camera
    // as the stream noted it, so its frames are recorded in order on the replay thread)
    if (threads < 2 || !rec_cur || debug || tail_on() || par_stream_order_only() || (hooks && temporal_pre_pending()) ||
        vk_xr_active()) {
        (threads < 2 || !rec_cur ? par_st.alone_off : debug ? par_st.alone_debug : par_st.alone_order)++;
        stream_cb = cb, stream_work = 0;
        suspend_ok = may_stop;
        replay(cmd, state, h);
        suspend_ok = false;
        if (stream_work >= 2 * par_seg_per()) par_st.cut_work += stream_work;   // (Triforce: what the helpers could have cut)
        return suspend_at;
    }
    // ((Triforce) RX_VK_DRY_SHORT=1, off unless set: a command buffer with too few draws and dispatches for two segments is
    // recorded here, as with the helper threads off, not by a dry pass and its one segment: the dry pass applied the stream's
    // state for nothing, and the segment walked the stream again on this thread. Counted as a small one (par_st.alone_small).
    // Measured elsewhere; off here until a lab pair says so)
    static const bool dry_short = getenv("RX_VK_DRY_SHORT") && atoi(getenv("RX_VK_DRY_SHORT")) != 0;
    if (dry_short && !hooks && count_work(h) < 2 * par_seg_per()) {   // (not with the temporal hooks: their dry pass tells them)
        par_st.alone_small++;
        stream_cb = cb, stream_work = 0;
        const bool was_split = split_off;
        split_off = true;
        suspend_ok = may_stop;
        replay(cmd, state, h);
        suspend_ok = false;
        split_off = was_split;
        return suspend_at;
    }
    // (RX_VK_SEG_EARLY) a big command buffer's segments handed out while its dry pass runs, planned from its count of draws and
    // dispatches (even parts of ~par_seg_per() each, at most par_seg_most()): not with the temporal hooks' told tail
    if (seg_early_on() && !hooks) {
        const int64_t counted = count_work(h);
        const auto u = early_until.find(counted);   // (the early tail's cut found here last time: the part before it)
        const int64_t total0 = u != early_until.end() && u->second > 0 && u->second < counted ? u->second : counted;
        // ((Triforce) a command buffer often stops at a wait the game has not met yet and goes on later: the dry pass covers only
        // the part before it. Planned over what the dry pass of this place in the frame before reached, when that is shorter; the
        // count of the headers alone put the later boundaries past the stop, never reached, and the replay thread recorded the rest)
        const int64_t total = cb_reached[cb_in_frame] > 0 && cb_reached[cb_in_frame] < total0 ? cb_reached[cb_in_frame] : total0;
        // ((Triforce) one segment a recorder at most (the helper threads and this thread, which records the last), one each
        // RX_VK_SEG_EARLY_PER draws and dispatches (default 128), the boundaries where the command buffer of this place in the
        // frames before spent equal recording time (segment_plan.h; RX_VK_SEG_BALANCE=0: equal counts). RX_VK_SEG_ONE_ROUND=0:
        // as before, one each par_seg_per() up to par_seg_most())
        static const bool one_round = !(getenv("RX_VK_SEG_ONE_ROUND") && atoi(getenv("RX_VK_SEG_ONE_ROUND")) == 0);
        static const bool balance = !(getenv("RX_VK_SEG_BALANCE") && atoi(getenv("RX_VK_SEG_BALANCE")) == 0);
        static const int64_t per = getenv("RX_VK_SEG_EARLY_PER") ? std::max(32, atoi(getenv("RX_VK_SEG_EARLY_PER"))) : 128;
        thread_local ::mkwvk::segment_plan::Profile profiles[64];
        const int n = one_round ? ::mkwvk::segment_plan::segment_count(total, per, ::mkwvk::segment_plan::recorders(threads, true),
                                                                       std::min(par_seg_most(), 16), true)
                                : (int)std::clamp<int64_t>(total / std::max<int64_t>(par_seg_per(), 1), 1, std::min(par_seg_most(), 16));
        if (n >= 2) {
            int64_t plan[16];
            ::mkwvk::segment_plan::Profile* const prof = balance ? &profiles[cb_in_frame] : nullptr;
            if (prof) ::mkwvk::segment_plan::balanced_targets(*prof, n, total, plan);
            else for (int k = 0; k + 1 < n; k++) plan[k] = total * (k + 1) / n;
            for (int k = 1; k + 1 < n; k++) plan[k] = std::max(plan[k], plan[k - 1] + 1);   // (rising: the hook looks for them in order)
            return replay_handle_early(cmd, h, may_stop, cb, threads, n, plan, counted, prof, &cb_reached[cb_in_frame]);
        }
    }
    // the dry pass: the state at every 64 draws and dispatches, the render conditions, the uniform updates (Triforce: and
    // the temporal hooks told, up to the first draw or dispatch that takes what they noted: par_tail)
    const auto t_dry0 = std::chrono::steady_clock::now();
    const NvnState start = state;
    const size_t ub0 = ub_updates.size();
    par_points.clear(), par_conds_reset(), dry_work = 0, dry_point_wanted = false;
    dry_marks_begin();
    dry_tail_find = hooks, par_tail_at = false;
    if (occ_live) occ_serial_give_up(cmd), occ_dry_cb = cb;   // (Triforce, RX_VK_OCC_QUERY: the segments count from here, each
                                                               // from its own resets; the dry pass's reports placed at cb's)
    dry_up_find = tail_wanted(), par_up_at = false;   // ((Triforce) the early tail: par_up)
    rmode = Mode::Dry;
    VkCommandBuffer none = cmd;
    suspend_ok = may_stop;
    replay(none, state, h);
    suspend_ok = false;
    rmode = Mode::Serial;
    dry_tail_find = false;
    dry_up_find = false;
    const uint8_t* const stop = suspend_at;   // (the segments end there)
    const int64_t total = dry_work;
    static double dry_ms, seg_ms, segs_n;
    static int64_t timed;
    dry_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_dry0).count();
    par_st.dry_ns += par_ns(t_dry0);
    // (segments of ~RX_VK_PARALLEL_SEG draws and dispatches (default 160), taken in order by the threads and submitted
    // as each is done with those before it: the GPU starts on the first while the rest are recorded)
    // (Triforce: over the part before the tail, the tail one more: stream_order.h cuts)
    const int64_t per = par_seg_per();
    if (total >= 2 * per) par_st.cut_work += total;
    // ((Triforce) the early tail: the gameplay upscale's dispatch (par_up) ends the segments, the told part's tail with them, and
    // the rest is recorded after them on this thread, where the early tail begins (tail_rest). A told part ending at that same
    // dispatch leaves its tail segment empty: none)
    const bool up = par_up_at;
    const bool tail = par_tail_at && !(up && par_tail.p == par_up.p);
    const int64_t until = tail ? par_tail.work : up ? par_up.work : total;
    std::vector<Segment> seg;
    seg.push_back({h, nullptr, &start, ub0, 0, 0, cb, hooks});
    const int most = par_seg_most();
    for (const size_t i : stream_order::cuts(par_points, until, per, most - (tail ? 1 : 0),
                                             [](const ParPoint& q) { return q.work; })) {
        const ParPoint& at = par_points[i];
        seg.back().end = at.p;
        seg.push_back({at.p, nullptr, &at.s, at.ub, at.cond, at.work, cb, hooks});
    }
    if (tail) {
        seg.back().end = par_tail.p;
        seg.push_back({par_tail.p, nullptr, &par_tail.s, par_tail.ub, par_tail.cond, par_tail.work, cb, false, true});
    }
    seg.back().end = up ? par_up.p : stop;
    par_st.work += total, par_st.tail_work += tail ? total - until : 0;
    if (seg.size() == 1 || (tail && seg.size() == 2)) {   // (one segment, and its tail: here, as the dry pass left the
        par_st.alone_small++;                                 // reports and conditions)
        for (const Segment& g : seg) record_segment(cmd, g);
        if (up) tail_rest(cmd, cb, stop);
        return stop;
    }
    par_st.segmented++, par_st.segments += (int64_t)seg.size(), par_st.tails += tail ? 1 : 0, par_st.used = true;
    stream_order::InOrder in_order(seg.size());   // (the tail waits for the segments before it: record_segment)
    if (tail)
        for (size_t k = 0; k < seg.size(); k++) seg[k].order = &in_order, seg[k].index = k;
    if (!par_pool.started) {
        par_pool.started = true;
        for (int i = 0; i < threads; i++) ::mkwvk::cxx_escape::spawn_needed("replay helper", par_worker_main);
        logf("vk: parallel replay: big command buffers recorded on %d threads in segments of ~%lld draws and dispatches",
             threads, (long long)per);
    }
    // what came before, to the GPU now (its uploads included); then each segment into a recording of its own (its
    // command buffer and uploads), recorded in order by the threads and submitted in order as they are done
    const auto t_set0 = std::chrono::steady_clock::now();   // (Triforce: the setup's time, ParStats)
    Recording& r = *rec_cur;
    end_pass(r.cmd);
    full_barrier(r.cmd);
    // (Triforce, 11-16) the textures the CPU keeps rewriting, looked at here: their uploads in r's too, not a segment's under the
    // recording lock (vk_texture.cpp texture_reupload_early, reupload_early.h; after the dry pass, which marked what this
    // command buffer draws into)
    texture_reupload_early();
    memory_sync_mirrors_before_segments();   // (in r's uploads, ahead of every segment)
    submit_recording(r, false, 0, true);   // (a part: no write-backs of its own, they are recorded at the recording's end)
    uint64_t& seq = par_seq;   // (the segments' order, across submissions and both paths: a recording's uploads precede it)
    const uint64_t base = ++seq;
    seq += seg.size();
    memory_rb_segments_begin(base, seg.size());   // (their order in the queue: memory_rb_refresh)
    struct Job {
        Recording* r;
        Segment g;
        uint64_t order;
        int index = 0;
        std::atomic<bool> done{false};
        bool uploads = false;
        int inits = 0;   // (texture_segment_end's)
        int64_t rec = 0;   // (Triforce: its recording's time, record_segment's)
        std::chrono::steady_clock::time_point handed;   // (when the threads were given it)
        std::atomic<bool> taken{false};   // (a thread records it: a helper, or the replay thread when it is the next to submit)
    };
    std::vector<std::unique_ptr<Job>> jobs;
    for (size_t k = 0; k < seg.size(); k++) {
        auto j = std::make_unique<Job>();
        if (seg_setup_par_on()) {   // ((Triforce) RX_VK_SEG_SETUP_PAR: begun by its job, run_job)
            j->r = &begin_segment_slot(rec_cur_value);
        } else {
            j->r = &begin_segment_recording(rec_cur_value);
            VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            vkResetCommandPool(dev.device, j->r->upload_pool, 0);
            vkBeginCommandBuffer(j->r->upload, &bi);
            gpu_time_begin(*j->r);   // (Triforce: its command buffers timed on the GPU as a recording's are; ended by the job)
        }
        j->g = seg[k];
        j->order = base + k;
        j->index = (int)k;
        jobs.push_back(std::move(j));
    }
    std::vector<VkCommandBuffer> inits;   // (each one's init command buffer, begun)
    {
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        for (auto& jp : jobs)
            if (jp->r->init && vkResetCommandPool(dev.device, jp->r->init_pool, 0) == VK_SUCCESS &&
                vkBeginCommandBuffer(jp->r->init, &bi) == VK_SUCCESS)
                inits.push_back(jp->r->init);
            else
                break;
    }
    if (inits.size() != jobs.size()) {
        // (one could not be begun: no worker has started, and the segments are not recorded. The whole command buffer is
        // recorded here as one segment, as a short one is, into what follows (the post-part as below): its new images are
        // made in queue order. The segments' recordings go unsubmitted; their slots come round again as unused ones)
        static int told;
        if (told++ < 8) logf("vk: parallel replay: a segment's init command buffer could not be begun: recorded on the replay thread");
        texture_set_segment(++seq);
        Recording& rest = begin_recording(rec_cur_value);
        full_barrier(rest.cmd);
        rec_cur = &rest;
        cmd = rest.cmd;
        rec_parts++;
        Segment whole = seg[0];
        // (Triforce: the part the dry pass told, then the tail; with the early tail's par_up the segments end at that dispatch)
        whole.end = seg.back().tail ? seg.back().p : up ? seg.back().end : stop;
        whole.order = nullptr;
        record_segment(cmd, whole);
        if (seg.back().tail) {
            Segment rest_of = seg.back();
            rest_of.order = nullptr;
            record_segment(cmd, rest_of);
        }
        if (up) tail_rest(cmd, cb, stop);   // ((Triforce) the early tail)
        return stop;
    }
    texture_segments_begin(inits.data(), inits.size());
    const auto t_seg0 = std::chrono::steady_clock::now();
    par_st.setup_ns += par_ns_between(t_set0, t_seg0);
    const int64_t wait0 = par_lock_wait_ns.load(), locks0 = par_locks.load();
    // (Triforce, 11-15) RX_VK_RECORDER: what the replay thread put in the recorder's ring (the segments' timestamps among it) run
    // before any segment is recorded directly; nothing goes into it again until par_active is let go (vk_recorder.h)
    ::mkwvk::rec::segments_begin();
    par_active = true;
    std::condition_variable seg_cv;
    std::mutex seg_mu;
    // (a segment's job, on whichever thread takes it first: Job::taken)
    const auto run_job = [&seg_cv, &seg_mu](Job* j) {
        texture_set_segment(j->order);
        texture_segment_worker(j->index);
        segment_begin_here(*j->r);   // ((Triforce) RX_VK_SEG_SETUP_PAR: its command buffers begun here, on its thread)
        texture_begin_recording(j->r->upload, j->r->value);
        draw_begin_recording(j->r->slot, j->r->cmd, j->r->value);
        VkCommandBuffer c = j->r->cmd;
        j->rec = record_segment(c, j->g);
        j->uploads = texture_uploads_recorded();
        j->inits = texture_segment_end(j->index);   // (after its last new image)
        texture_segment_worker(-1);
        gpu_time_end(*j->r, j->uploads);
        occ_copy_slot(*j->r);   // ((Triforce) RX_VK_OCC_COPY)
        memory_segment_early_wb(c, j->order, occ_live && rec_timeline);   // ((Triforce, 11-26) RX_VK_EARLY_WB)
        draw_end_recording(c);   // ((Triforce, 12-05) its depth images home: depth_layouts.h)
        host_read_barrier(c);
        vkEndCommandBuffer(j->r->upload);
        vkEndCommandBuffer(j->r->cmd);
        {
            std::lock_guard l(seg_mu);
            j->done = true;
        }
        seg_cv.notify_all();
    };
    {
        std::lock_guard lk(par_pool.mu);
        for (auto& jp : jobs) {
            Job* j = jp.get();
            j->handed = std::chrono::steady_clock::now();
            par_pool.jobs.push_back([j, run_job] {
                if (j->taken.exchange(true)) return;   // (the replay thread has it, below)
                par_st.wake_ns += par_ns(j->handed), par_st.wakes++;
                run_job(j);
            });
            par_pool.pending++;
        }
        // ((Triforce) for the helper threads spinning for work: they see the jobs without the wake that follows)
        par_pool.queued.store((int)par_pool.jobs.size(), std::memory_order_release);
    }
    par_pool.cv.notify_all();
    bool init_lost = false;
    for (auto& jp : jobs) {   // (in order, each as soon as it is done)
        Job* j = jp.get();
        // (Triforce, 11-15) the next segment to submit, which no helper thread has begun: recorded here, where the replay thread
        // only waited before (its core is the one kept for the replay, HOS_RESERVE_CORE, and idle meanwhile). It is the one the
        // queue needs next: none it submits after it waits on it, and a job waits only on the segments before it (the tail,
        // InOrder), all of them done by now. RX_VK_PARALLEL_OWN=0: the helper threads alone, as before
        if (!init_lost && par_own_on() && !j->taken.exchange(true)) {
            const auto t_own = std::chrono::steady_clock::now();
            run_job(j);
            par_st.own_ns += par_ns(t_own), par_st.own++;
        }
        if (!j->done.load()) {   // ((Triforce) a helper records it: a spin for its end first, RX_VK_HELPER_SPIN_US, helper_spin.h)
            int64_t spent = 0;
            const bool ended = helper_spin::until([j] { return j->done.load(std::memory_order_acquire); }, helper_spin::spin_ns(),
                                                  &spent);
            par_st.seg_spin_ns += spent;
            (ended ? par_st.seg_spun : par_st.seg_slept)++;
        }
        {
            std::unique_lock l(seg_mu);
            seg_cv.wait(l, [j] { return j->done.load(); });
        }
        if (j->inits < 0) init_lost = true;   // (its init command buffer could not be ended: the replay stops, below)
        if (init_lost) continue;              // (nothing from it on is submitted)
        draw_flush_recording(j->r->slot);
        VkCommandBufferSubmitInfo cb[3]{{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO}, {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO},
                                        {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO}};
        uint32_t n = 0;
        // ((Triforce) the pieces its init and its upload command buffers went on in, vk_texture.h UploadPiece: then each of the
        // two and its pieces alone, in the same order, and its commands after them)
        std::vector<VkCommandBuffer> alone;
        {
            const size_t a = j->r->pieces.size();
            texture_upload_pieces(j->r->init, j->r->pieces);
            const size_t b = j->r->pieces.size();
            texture_upload_pieces(j->r->upload, j->r->pieces);
            if (j->r->pieces.size() != a) {
                pieces_alone(alone, j->inits > 0 ? j->r->init : VK_NULL_HANDLE, j->r->pieces, a, b);
                pieces_alone(alone, j->uploads ? j->r->upload : VK_NULL_HANDLE, j->r->pieces, b, j->r->pieces.size());
            }
        }
        if (alone.empty() && j->inits > 0) cb[n++].commandBuffer = j->r->init;   // (new images made in it or after it: first in the queue)
        if (alone.empty() && j->uploads) cb[n++].commandBuffer = j->r->upload;
        cb[n++].commandBuffer = j->r->cmd;
        VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
        si.commandBufferInfoCount = n;
        si.pCommandBufferInfos = cb;
        // (Triforce, RX_VK_OCC_QUERY: the segment's recording holds the queries of the reports it measured, and is submitted
        // here, not by submit_recording: it signals the recordings' timeline with the next number too (the replay thread,
        // replay_mu, in queue order: the batch before it is flushed first) and is sealed by it once dev.present_mu is let
        // go (declared before the lock), so its counts are read and written when the GPU is done. Before, its slot was
        // never sealed and its counts were dropped as "never sent" when the slot came round: 83% of them at Castle Town.
        // Off: nothing of this, the submit as before)
        VkSemaphoreSubmitInfo occ_sig{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
        uint64_t occ_seq = 0;
        if (occ_live && rec_timeline) {
            occ_seq = ++rec_seq;
            occ_sig.semaphore = rec_timeline, occ_sig.value = occ_seq, occ_sig.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            si.signalSemaphoreInfoCount = 1, si.pSignalSemaphoreInfos = &occ_sig;
        }
        struct OccSeal {
            Recording& rec;
            uint64_t at;
            ~OccSeal() {
                if (occ_live && rec.submitted) occ_seal(rec, at);
            }
        } occ_sealed{*j->r, occ_seq};
        const auto t_sub = std::chrono::steady_clock::now();
        std::lock_guard lk(dev.present_mu);
        queue_flush_locked();
        if (!alone.empty()) submit_alone_locked(alone.data(), alone.size());   // ((Triforce) above)
        VkSemaphoreSubmitInfo bind_wait;   // (Triforce: after the memory of the mirrors' new pieces is bound, vk_memory.cpp)
        if (memory_mirror_bind_wait(&bind_wait)) si.waitSemaphoreInfoCount = 1, si.pWaitSemaphoreInfos = &bind_wait;
        si.pNext = reflex_submit_id(si.pNext);   // ((Triforce) 11-24, NVIDIA Reflex: the game frame this work belongs to)
        VkResult res = vkQueueSubmit2(dev.queue, 1, &si, j->r->fence);
        if (res != VK_SUCCESS) res = submit_again(res, si, j->r->fence);   // (refused for want of memory: made again, submit_retry.h)
        par_st.submit_ns += par_ns(t_sub);
        if (j->index == 0) par_st.first_ns += par_ns(t_dry0);   // (Triforce: the GPU's first work of this command buffer)
        j->r->submitted = res == VK_SUCCESS;
        memory_segment_early_submitted(j->order, j->r->submitted ? occ_seq : 0);   // ((Triforce, 11-26) RX_VK_EARLY_WB)
        if (res != VK_SUCCESS) logf("vk: segment submit %llu failed (%d)", (unsigned long long)j->r->value, (int)res);
        if (res == VK_ERROR_DEVICE_LOST) device_lost();
    }
    {
        std::unique_lock lk(par_pool.mu);
        par_pool.done.wait(lk, [] { return par_pool.pending == 0; });
    }
    if (init_lost)   // (every worker done: none is left with a job)
        replay_fatal("a parallel replay segment's init command buffer could not be ended: new images lost their first layout "
                     "change, and the work after it may use them");
    par_active = false;
    texture_segments_begin(nullptr, 0);
    {
        int64_t longest = 0;
        for (auto& jp : jobs) longest = std::max(longest, jp->rec);
        par_st.longest_ns += longest;
    }
    seg_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_seg0).count();
    par_st.wait_ns += par_ns(t_seg0);
    segs_n += (double)seg.size();
    static double wait_ms, locks_n;
    wait_ms += (par_lock_wait_ns.load() - wait0) / 1e6, locks_n += (double)(par_locks.load() - locks0);
    if (++timed % 240 == 0) {
        logf("vk: parallel replay, a command buffer: dry pass %.2f ms, segments %.2f ms (%.1f of them), lock taken %.0f "
             "times, waited for %.2f ms (all threads)", dry_ms / 240, seg_ms / 240, segs_n / 240, locks_n / 240, wait_ms / 240);
        dry_ms = seg_ms = segs_n = wait_ms = locks_n = 0;
    }
    // what follows, after them all (the uniform updates are written to guest memory at the submission's end)
    const auto t_post = std::chrono::steady_clock::now();
    texture_set_segment(++seq);
    Recording& nr = begin_recording(rec_cur_value);
    // (Triforce) the page table's changes of the segments, which the queue ran in the segments' order, once more in the
    // order they were made: in this recording's uploads, after them all (vk_memory.cpp par_table_log)
    memory_table_segments_end();
    full_barrier(nr.cmd);
    rec_cur = &nr;
    cmd = nr.cmd;
    rec_parts += (int)seg.size() + 1;
    par_st.post_ns += par_ns(t_post);
    if (up) tail_rest(cmd, cb, stop);   // ((Triforce) the early tail: from the gameplay upscale's dispatch on, into this recording)
    return stop;
}
void tail_rest(VkCommandBuffer& cmd, uint64_t cb, const uint8_t* stop) {
    Segment g{par_up.p, stop, &par_up.s, par_up.ub, par_up.cond, par_up.work, cb};
    tail_here = true;
    record_segment(cmd, g);
    tail_here = false;
}

// ---- the rx_* functions ----

// ---- a benchmark (RX_VK_BENCH=<present>[,<times>], default 50 times): the frame before that present replayed again and
// again, the game held (its next present waits) and the recordings kept (the replayed value the host frees them by
// is held at the frame's start); the replay's CPU time each time, logged. The same frame every time: what a change to
// the replay costs or saves, without the title scenes' differences. ----
std::vector<std::vector<uint64_t>> frame_submits;   // (this frame's submits' handles)
uint64_t frame_first_value = 0;
std::atomic<uint64_t> replayed_hold{0};             // (0: none)

void bench_replay(const std::vector<uint64_t>& handles) {
    const uint64_t value = pushed.load();   // (reached already: no slot waits on it)
    rec_value_now = value;
    ub_first_of_recording = ub_updates.size();
    Recording& first = begin_recording(value);
    memory_begin_submission();
    memory_gpu_writes_begin();   // (RX_VK_UB_SNAPSHOT's guard: a submission's start, not a part's: maybe_split, tail_begin)
    full_barrier(first.cmd);
    rec_cur = &first, rec_cur_value = value, rec_parts = 0, part_work = 0, part_end_wanted = false;
    VkCommandBuffer cmd = first.cmd;
    for (uint64_t h : handles)
        if (h) replay(cmd, *cur_state, reinterpret_cast<const uint8_t*>(h));
    Recording& r = *rec_cur;
    rec_cur = nullptr;
    end_pass(r.cmd);
    event_writes_flush(r.cmd, "barrier (events' held writes, before the recording's end)");   // ((Triforce) as finish_recording)
    flush_ub_updates(r.cmd);
    texture_end_recording(r.cmd), memory_end_submission(r.cmd);
    full_barrier(r.cmd);
    submit_recording(r, false);
}

void bench_frame(int64_t presents) {
    static int64_t at = -2;
    static int times = 50;
    if (at == -2) {
        at = -1;
        if (const char* e = getenv("RX_VK_BENCH")) {
            at = atoll(e);
            if (const char* c = strchr(e, ',')) times = std::max(1, atoi(c + 1));
        }
    }
    if (at < 0 || presents + 1 != at || frame_submits.empty()) return;
    replayed_hold = std::max<uint64_t>(1, frame_first_value - 1);
    int64_t draws0 = 0, sk = 0, di = 0, pl = 0;
    draw_stats(&draws0, &sk, &di, &pl);
    std::vector<double> ms;
    int64_t prof0[PROF_COUNT];
    prof_full++;   // (every phase timed, not one draw in eight: the A/B differences are small)
    std::memcpy(prof0, prof_ns, sizeof prof0);
    const size_t ub_before = ub_updates.size();
    queue_flush();
    for (int i = 0; i < times; i++) {
        vkDeviceWaitIdle(dev.device);
        ub_updates.resize(ub_before);   // (the last time's uniform updates are written: as if pruned)
        const auto t0 = std::chrono::steady_clock::now();
        for (const auto& h : frame_submits) bench_replay(h);
        ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    }
    vkDeviceWaitIdle(dev.device);
    prof_full--;
    int64_t draws1 = 0;
    draw_stats(&draws1, &sk, &di, &pl);
    replayed_hold = 0;
    std::vector<double> sorted = ms;
    std::sort(sorted.begin(), sorted.end());
    double sum = 0;
    for (double v : ms) sum += v;
    logf("vk: bench: the frame before present %lld (%zu submits, %lld draws) replayed %d times: median %.2f ms, min %.2f, "
         "mean %.2f, max %.2f", (long long)at, frame_submits.size(), (long long)((draws1 - draws0) / times), times,
         sorted[sorted.size() / 2], sorted.front(), sum / times, sorted.back());
    static const char* names[PROF_COUNT] = {"submit", "present", "draw", "descriptors", "texture lookups", "uploads",
                                            "pipelines", "programs", "commands", "dispatch", "memory sync",
                                            "queue submit", "slot wait"};
    char line[600];
    int n = snprintf(line, sizeof line, "vk: bench: a replay's time (ms):");
    for (int i = 2; i < PROF_COUNT; i++)
        n += snprintf(line + n, sizeof line - n, " %s %.2f%s", names[i], (prof_ns[i] - prof0[i]) / (double)times / 1e6,
                      i + 1 < PROF_COUNT ? "," : "");
    logf("%s", line);
}

/// A slow submit (over 15 ms): what took its time, logged (60 of them). The stalls in it are exact (PROF, PROF_EXACT); the
/// per-draw phases' cheap part is sampled, one draw in eight (PROF_HOT): an estimate, exact with RX_VK_PROF_ALL=1
struct SlowWatch {
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    int64_t prof0[PROF_COUNT];
    int64_t ms0[4];   // (hookshot: memory sync's parts and the lock wait, at the start)
    const char* what;
    int64_t gw0 = tl_gpu_wait_ns, gwn0 = tl_gpu_waits;   // ((Triforce, 11-26) this thread's GPU waits, at the start)
    explicit SlowWatch(const char* w) : what(w) {
        std::memcpy(prof0, prof_ns, sizeof prof0);
        for (int i = 0; i < 3; i++) ms0[i] = memsync_part_ns[i].load(std::memory_order_relaxed);
        ms0[3] = memsync_lock_wait_ns.load(std::memory_order_relaxed);
    }
    ~SlowWatch() {
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        static int logged;
        if (ms < 15.0 || logged >= 80 || presents_now < 600) return;   // (after the first load)
        logged++;
        static const char* names[PROF_COUNT] = {"submit", "present", "draw", "descriptors", "texture lookups",
                                                "uploads", "pipelines", "programs", "commands", "dispatch",
                                                "memory sync", "queue submit", "slot wait"};
        char line[600];
        int k = snprintf(line, sizeof line, "vk: slow %s: %.1f ms:", what, ms);
        for (int i = 2; i < PROF_COUNT; i++) {
            const double d = (prof_ns[i] - prof0[i]) / 1e6;
            if (d >= 1.0) k += snprintf(line + k, sizeof line - k, " %s %.1f", names[i], d);
        }
        {   // (hookshot: which part of "memory sync" it was: the pools' refresh [and its lock waits], the capture, the written pages collected.
            // Counted across threads, so a part another thread spent meanwhile shows too)
            const double a = (memsync_part_ns[0].load(std::memory_order_relaxed) - ms0[0]) / 1e6,
                         b = (memsync_part_ns[1].load(std::memory_order_relaxed) - ms0[1]) / 1e6,
                         c = (memsync_part_ns[2].load(std::memory_order_relaxed) - ms0[2]) / 1e6,
                         w = (memsync_lock_wait_ns.load(std::memory_order_relaxed) - ms0[3]) / 1e6;
            if (a + b + c >= 1.0 || w >= 1.0)
                k += snprintf(line + k, sizeof line - k, " [memory sync: maps %.1f (lock waits %.1f), capture %.1f, collect %.1f]", a, w, b, c);
        }
        {   // ((Triforce, 11-26) this thread's GPU waits in it: GpuWaitTimer)
            const double g = (tl_gpu_wait_ns - gw0) / 1e6;
            if (g >= 1.0) k += snprintf(line + k, sizeof line - k, " [GPU waits %.1f in %lld]", g, (long long)(tl_gpu_waits - gwn0));
        }
        logf("%s", line);
    }
};

/// The memory work before a submission's recording: the pools mapped, its capture taken, the other writes collected
/// (replay_mu held). In the order of the submits: one behind its queue's stopped one (submit_job) has it done as it comes.
void submit_memory_work(uint64_t value) {
    PROF(PROF_MEMSYNC);
    const auto m0 = std::chrono::steady_clock::now();
    memory_sync();
    const auto m1a = std::chrono::steady_clock::now();
    memsync_part_ns[0] += std::chrono::duration_cast<std::chrono::nanoseconds>(m1a - m0).count();
    // (the capture takes only the mirrored pools' pages, the collection the rest: skipping it whenever a capture was
    // taken, which with the replay thread is at every submit, left every other CPU write uncollected. Textures never
    // saw them: MK World's font cache kept its first glyphs (the menus lost letters), CPU-streamed terrain went stale)
    const auto m1 = std::chrono::steady_clock::now();
    memory_take_capture(value, completed());
    const auto m2 = std::chrono::steady_clock::now();
    memory_collect_written();
    const auto m3 = std::chrono::steady_clock::now();
    memsync_part_ns[1] += std::chrono::duration_cast<std::chrono::nanoseconds>(m2 - m1).count();
    memsync_part_ns[2] += std::chrono::duration_cast<std::chrono::nanoseconds>(m3 - m2).count();
    {   // (every 600 submits: what the memory work before a submit's recording cost)
        static double a, b, c;
        static int64_t k;
        a += std::chrono::duration<double, std::milli>(m1 - m0).count();
        b += std::chrono::duration<double, std::milli>(m2 - m1).count();
        c += std::chrono::duration<double, std::milli>(m3 - m2).count();
        if (++k % 600 == 0) {
            logf("vk: a submit's memory work (ms): maps %.2f, capture taken %.2f, writes collected %.2f", a / 600, b / 600, c / 600);
            a = b = c = 0;
        }
    }
}

// ---- the game's queues ordered by their events (RX_VK_EVENT_WAITS=0: every submit in the order it came, as before) ----
// MK World's two worker queues pass stages back and forth with events: a command buffer waits (nvnCommandBufferWaitEvent)
// for the other queue's to reach a stage, several times a frame, and the two are submitted one after the other.
// Replayed one after the other on the one Vulkan queue, the first went past waits for work the second had not done
// yet: what that work writes was read before it was written (55% of the waits). Now a submission is replayed as it
// comes as far as its waits allow, and what it recorded goes to the GPU; at a wait not met it stops, and its queue's
// later submits wait behind it (their memory work done in turn). Once another queue's work has signalled the event
// it goes on from there, as on the console, where it would have waited on the GPU. A present, a released texture or
// program, a wait from another thread for the replay, or RX_VK_HOLD_MS (default 3) with one stopped, and the stopped
// ones go on as their waits allow, the oldest past its wait whenever all of them wait. The timeline is signalled as
// far as no older submission is unfinished. (Holding a whole submission until the other queue's came, as this did
// first, had the registrations made meanwhile reach its draws before it: the menus' scenes in rectangles of fog.)
struct LaterSubmit {
    std::vector<uint64_t> handles;
    uint64_t value = 0;
};
struct QueueRun {   // (a queue stopped at a wait)
    bool waiting = false;
    std::vector<uint64_t> handles;   // (the submission it stopped in)
    int cb = 0;                      // (its command buffer, and the wait there)
    const uint8_t* p = nullptr;
    uint64_t value = 0;
    std::deque<LaterSubmit> later;   // (its queue's submits since)
    bool blocked() const { return waiting || !later.empty(); }
    uint64_t oldest() const { return waiting ? value : later.front().value; }
    uint64_t at_present = 0;         // (Triforce-dev: the oldest() it was stopped with at the last present; drain_stale)
};
std::unordered_map<uint64_t, QueueRun> qruns;
std::atomic<int> blocked_n{0}, drain_waiters{0};    // (queues stopped, for the other threads; those in wait_queue_empty)
std::chrono::steady_clock::time_point blocked_since;
// ((Triforce) RX_VK_SYNC_WATCH_EVENT=1, off unless set) what wakes sync_watch (see there): a stopped queue and the CPU's signals,
// not a millisecond's sleep. It changes when the order thread runs, so it is for the lab to measure first
bool sync_watch_event_on() {
    static const bool v = [] {
        const char* e = getenv("RX_VK_SYNC_WATCH_EVENT");
        const bool on = e && *e && atoi(e) != 0;
        if (on) logf("vk: the stopped queues' watch woken by a stopped queue and by the CPU's signals, not every millisecond "
                     "(RX_VK_SYNC_WATCH_EVENT=1; unset: every millisecond, as before)");
        return on;
    }();
    return v;
}
// (its lock, taken last and held for nothing else, and its condition variable: the process's, never destroyed, so a watch
// asleep in it at the exit meets no destructor)
struct OrderWatch {
    std::mutex mu;
    std::condition_variable cv;
};
OrderWatch& order_watch() {
    static OrderWatch* const w = new OrderWatch;
    return *w;
}
// (the event-driven watch started: set before its thread, at the first submit with the order kept, and only with
// RX_VK_SYNC_WATCH_EVENT on. Unset, nothing below is stored or kicked)
std::atomic<bool> order_watch_on{false};
std::atomic<int64_t> blocked_since_ns{0};   // (blocked_since, for the watch's timed wait: read without sync_order_mu)
std::atomic<uint64_t> blocked_gen{0};       // (stopped intervals begun: a timed wait for an earlier one's deadline is redone)
// (the watch's wakes, logged with the order's stats (log_order_stats): its sleeps with nothing stopped, until a deadline or a
// kick, and of a millisecond; its looks; the kicks)
std::atomic<int64_t> st_watch_waits[3], st_watch_looks{0}, st_watch_kicks{0};
void sync_watch_kick() {
    st_watch_kicks.fetch_add(1, std::memory_order_relaxed);
    OrderWatch& w = order_watch();
    { std::lock_guard lk(w.mu); }   // (the watch is asleep, or has yet to test again under it: no wake-up is lost)
    w.cv.notify_one();
}
uint64_t done_max = 0, signaled = 0;                // (the newest value recorded whole; the timeline's last signal)
int64_t st_stops, st_resumed, st_forced_waits, st_forced[4], st_resume_captures;   // (made to go by: presents, releases, waits, time)
// (the game's threads in a wait for the GPU on recorded work of their own queue (GpuWaiter, at wait()), and when the last such
// wait ended; how often the stopped queues were held on past hold_ms for such a wait, and how often they were then made to go
// at the bound: hold_gpu.h, hold_gpu_holds)
std::atomic<int> gpu_waiters{0};
std::atomic<int64_t> gpu_wait_end_ns{0};
std::atomic<int64_t> st_hold_gpu{0}, st_hold_gpu_forced{0};
// ((Triforce, 11-22, the performance audit's THREAD-11) the holds of the fence waits that need stopped work (wait(), wait_hold.h):
// counted for the order line; and RX_VK_WAIT_HOLD_PAUSE_US, read once: 0, a yield a look, as before)
wait_hold::Stats hold_stats;
int64_t wait_hold_pause_ns() {
    static const int64_t v = wait_hold::pause_ns(getenv("RX_VK_WAIT_HOLD_PAUSE_US"));
    return v;
}
double st_stopped_max_ms;
extern int64_t st_present_waits, st_present_waits_out, st_present_wait_submits;
bool event_waits_on() {
    static const bool v = !getenv("RX_VK_EVENT_WAITS") || atoi(getenv("RX_VK_EVENT_WAITS")) != 0;
    return v;
}
// ((Triforce, 11-22, the performance audit's SYNC-59, after Source B's; RX_VK_ORDER_WAKE=1, off unless set; the lab knob
// orderwake) A queue stopped at a wait for an event goes on when a submit's schedule() finds the wait met. A signal of
// the CPU's (nvnEventSignal) wakes no one: event_signal_queued only queues it, on purpose (its thread is the frame's
// critical path), and the stop waits for the order thread's next Sleep(1), or for a game thread's wait that yields up
// to 3 ms and then forces it. With this on the order thread waits on an event, 1 ms at most, which the signal sets
// while a queue is stopped (one SetEvent, no lock of the renderer's, no replay on the signalling thread); and a game
// thread's wait that sees a signal pending lets the stopped queues whose waits are met go on, as sync_settle does,
// before it yields. Nothing is forced: schedule() resumes met waits only
bool order_wake_on() {
    static const bool env = [] {
        const char* e = getenv("RX_VK_ORDER_WAKE");
        const bool v = e && atoi(e) != 0;
        if (v) logf("vk: the order thread woken by the CPU's event signals while a queue is stopped (RX_VK_ORDER_WAKE=1)");
        return v;
    }();
    return env || lab_ab::on("orderwake");
}
std::atomic<HANDLE> order_wake_event{nullptr};   // (auto-reset; made by the order thread, sync_watch, at its start)
std::atomic<int64_t> st_wake_sets{0};            // (signals that set it)
int64_t st_wake_looks, st_wake_resumes;          // (sync_order_mu: looks a wake or a waiting thread made, and those that let work on)
int hold_ms() {
    // (50: with the replay caught up, the worker queue's submission came up to 16 ms before the one that lets it on;
    // at 3 ms it went past its waits ~80 times a race. The game never waits for it before that submit)
    static const int v = getenv("RX_VK_HOLD_MS") ? std::max(0, atoi(getenv("RX_VK_HOLD_MS"))) : 50;
    return v;
}
const uint8_t* op_next(const uint8_t* p) {
    nvn_op_hdr h;
    std::memcpy(&h, p, sizeof h);
    return p + h.size;
}
nvn_p_wait_event wait_at(const uint8_t* p) {   // (p: a wait op)
    nvn_op_hdr h;
    std::memcpy(&h, p, sizeof h);
    return payload<nvn_p_wait_event>(p + 8, h.size - 8);
}
bool wait_met_at(const uint8_t* p) {
    const nvn_p_wait_event w = wait_at(p);
    ev_cpu_apply();
    return event_wait_met(event_value_in(ev_values, w.gpu), w.mode, w.value);
}
uint64_t oldest_unfinished() {
    uint64_t m = UINT64_MAX;
    for (const auto& [queue, q] : qruns)
        if (q.blocked()) m = std::min(m, q.oldest());
    return m;
}
// ---- (from PR 430, YunaraDebugs) Releases while queues are stopped: kept until the stopped work has gone on, instead of making it
// go at once (drain 1). Made to go early, a queue's work ran before the work it waits for, and about every 13th frame in Kokiri a
// pass read what was not there yet: the ground fog thinner for that frame, the light dimmed. The stopped work runs as before, at
// its wait, a present or hold_ms; the release follows it. RX_VK_RELEASE_DRAIN=1: as before ----
void do_texture_released(const nvn_tex* t);
void do_program_released(const nvn_prog* p);
// ((Triforce, THREAD-68) counted by the lock census, RX_VK_LOCK_CENSUS; a std::mutex otherwise)
lock_census::CensusMutex held_mu{"held_mu"};   // (its own: sync_order_mu is held while whole submissions replay, and every release waited for them)
std::vector<nvn_tex> held_tex_releases;    // (held_mu)
std::vector<nvn_prog> held_prog_releases;  // (held_mu)
std::atomic<int64_t> st_held_releases{0};
bool hold_releases() {
    static const bool v = !getenv("RX_VK_RELEASE_DRAIN") || atoi(getenv("RX_VK_RELEASE_DRAIN")) == 0;
    return v;
}
// ((Triforce, 11-22, the performance audit's MEM-85, after Source B's idea; release_queue.h) RX_VK_RELEASE_QUEUE=1, off unless set
// (the lab knob relq in its phases): every release without the replay thread goes to these lists, stopped queue or not, a
// texture's with the write generation of its call, and the replaying thread applies them (releases_apply_locked)
struct QueuedTexRelease { nvn_tex t; WriteGen gen; };
std::vector<QueuedTexRelease> queued_tex_releases;   // (held_mu)
std::vector<nvn_prog> queued_prog_releases;          // (held_mu)
std::atomic<size_t> queued_releases{0};              // (both lists' length: written under held_mu, read without it)
std::mutex rel_waits_mu;
release_queue::Waits rel_waits;                      // (rel_waits_mu: the releases' count, release_count)
bool release_queue_on() {
    static const char* env = getenv("RX_VK_RELEASE_QUEUE");
    static const bool told = [] {
        if (release_queue::on(env, false))
            logf("vk: RX_VK_RELEASE_QUEUE=1: texture and program releases go to the replaying thread, applied at the next "
                 "submission's replay or present with no queue stopped (after the stopped work otherwise)");
        return true;
    }();
    (void)told;
    return release_queue::on(env, lab_ab::on("relq"));
}
/// A release counted: took_ns its time the old way (sync_drain and the replay's lock), or -1 queued; a line every 600 releases
/// when one of them waited 0.5 ms or more or went to the queue
void release_count(int64_t took_ns) {
    std::lock_guard lk(rel_waits_mu);
    if (took_ns < 0) rel_waits.note_queued();
    else rel_waits.note(took_ns);
    if (!rel_waits.due()) return;
    if (rel_waits.worth_a_line())
        logf("vk: releases (%lld): %lld waited for the replay or its order (%.1f ms in all, %.2f ms at most), %lld queued for the "
             "replaying thread (RX_VK_RELEASE_QUEUE)", (long long)(rel_waits.n + rel_waits.queued), (long long)rel_waits.waited,
             rel_waits.ns / 1e6, rel_waits.max_ns / 1e6, (long long)rel_waits.queued);
    rel_waits.reset();
}
/// (replay_mu held) The queued releases applied, when no queue is stopped: at a submission's replay start and in a present,
/// and by update_blocked after the stopped work
void releases_apply_locked() {
    if (!release_queue::apply_now(queued_releases.load(std::memory_order_acquire), blocked_n.load())) return;
    std::vector<QueuedTexRelease> ts;
    std::vector<nvn_prog> ps;
    {
        std::lock_guard hl(held_mu);
        ts.swap(queued_tex_releases);
        ps.swap(queued_prog_releases);
        queued_releases.store(0, std::memory_order_release);
    }
    for (const QueuedTexRelease& q : ts) {   // (as do_texture_released, the replay's lock held already)
        mkwvk::texture_released(q.t.serial);
        mkwvk::texture_released_at(&q.t, q.gen);
    }
    for (const nvn_prog& p : ps) program_released_after_reads(&p);   // (as do_program_released)
}
void update_blocked() {
    int n = 0;
    for (const auto& [queue, q] : qruns) n += q.blocked();
    const int was = blocked_n.load();
    const bool mem_was = ev_wait_in_memory.load(std::memory_order_acquire);
    const bool watched = order_watch_on.load(std::memory_order_acquire);   // ((Triforce) RX_VK_SYNC_WATCH_EVENT on, its watch started)
    if (n && !was) {
        blocked_since = std::chrono::steady_clock::now();
        if (watched) {
            blocked_since_ns.store(std::chrono::duration_cast<std::chrono::nanoseconds>(blocked_since.time_since_epoch()).count());
            blocked_gen.fetch_add(1);
        }
    }
    // ((Triforce, 11-22, SYNC-29) a stopped queue waits on an event nothing has set: its value comes from guest memory
    // (event_value_in), and a plain store there lets it on with no signal counted. Such a wait keeps every look
    bool in_memory = false;
    for (const auto& [queue, q] : qruns)
        if (q.waiting && ev_values.find(wait_at(q.p).gpu) == ev_values.end()) in_memory = true;
    ev_wait_in_memory.store(in_memory, std::memory_order_release);
    blocked_n = n;
    // ((Triforce, RX_VK_SYNC_WATCH_EVENT) the watch is told of what it cannot see by itself: a queue stopped where none was (its
    // hold_ms starts), or one now stopped at an event whose value is guest memory's (looked at every millisecond from now on)
    if (watched && n && (!was || (!mem_was && in_memory))) sync_watch_kick();
    if (!n) {   // (the stopped work has gone on: its releases now)
        std::vector<nvn_tex> ts;
        std::vector<nvn_prog> ps;
        {
            std::lock_guard hl(held_mu);
            ts.swap(held_tex_releases);
            ps.swap(held_prog_releases);
        }
        for (const nvn_tex& t : ts) do_texture_released(&t);
        for (const nvn_prog& p : ps) do_program_released(&p);
        if (queued_releases.load(std::memory_order_acquire)) {   // ((Triforce, 11-22, MEM-85) RX_VK_RELEASE_QUEUE's, after them)
            std::lock_guard lk(replay_mu);
            releases_apply_locked();
        }
    }
}
void log_order_stats() {
    logf("vk: queues ordered by their events: %lld submissions stopped at a wait, %lld went on once it was reached, %lld "
         "waits gone past; made to go by presents %lld, releases %lld, waits for the replay %lld, %d ms %lld (stopped "
         "%.2f ms at most); waits met %lld, not met %lld; captures at a CPU event's wait %lld", (long long)st_stops, (long long)st_resumed,
         (long long)st_forced_waits, (long long)st_forced[0], (long long)st_forced[1], (long long)st_forced[2], hold_ms(),
         (long long)st_forced[3], st_stopped_max_ms, (long long)st_waits_met, (long long)st_waits_unmet,
         (long long)st_resume_captures);
    if (st_met_stops || st_hold_gpu.load(std::memory_order_relaxed))
        logf("vk: the order's late data: %lld waits met on arrival stopped once for a capture (RX_VK_MET_WAIT_CAPTURE); the stopped "
             "queues held past %d ms %lld times while a thread waited for the GPU, %lld of them made to go at the bound "
             "(RX_VK_HOLD_GPU_WAIT)", (long long)st_met_stops, hold_ms(), (long long)st_hold_gpu.load(std::memory_order_relaxed),
             (long long)st_hold_gpu_forced.load(std::memory_order_relaxed));
    if (order_watch_on.load(std::memory_order_relaxed))   // ((Triforce) RX_VK_SYNC_WATCH_EVENT=1)
        logf("vk: the stopped queues' watch (RX_VK_SYNC_WATCH_EVENT=1): slept %lld times with nothing stopped, %lld until a "
             "deadline or a kick, %lld a millisecond; looked %lld times; kicked %lld times",
             (long long)st_watch_waits[0].load(), (long long)st_watch_waits[1].load(), (long long)st_watch_waits[2].load(),
             (long long)st_watch_looks.load(), (long long)st_watch_kicks.load());
    // ((Triforce, 11-22, SYNC-59) the wakes: under about one that lets work on a second, the switch is not worth having)
    if (st_wake_sets.load(std::memory_order_relaxed) || st_wake_looks)
        logf("vk: the order's wakes (RX_VK_ORDER_WAKE): %lld CPU signals woke the order thread while a queue was stopped; %lld looks "
             "after a wake or from a waiting thread, %lld of them let stopped work on", (long long)st_wake_sets.load(std::memory_order_relaxed),
             (long long)st_wake_looks, (long long)st_wake_resumes);
    if (st_present_waits)
        logf("vk: presents that waited for their frame's signal: %lld (%lld in vain; %lld submissions replayed meanwhile)",
             (long long)st_present_waits, (long long)st_present_waits_out, (long long)st_present_wait_submits);
    if (hold_stats.holds.load(std::memory_order_relaxed)) {   // ((Triforce, THREAD-11) wait_hold.h)
        char line[512];
        wait_hold::describe(hold_stats, wait_hold_pause_ns(), line, sizeof line);
        logf("%s", line);
    }
}

// ---- a burst: the pieces replayed one after the other with no memory work between them (a submit's job: its own
// piece and those of the stopped queues it lets on, then theirs again: MK World's two queues pass five or six stages
// back and forth a frame) go into one recording. Each piece had its own, and its memory sync, write-backs and submit:
// ~8 a frame. The burst's recording is tagged with the newest value among them (what is used in it is kept until
// that one is done; the timeline is signalled at its end as far as allowed, as for any). ----
bool burst_open = false;
uint64_t burst_value = 0;
uint64_t burst_signals = 0;   // ((Triforce, 11-22, SYNC-29) the CPU's signals counted when the burst began: sync_order_mu)
void burst_begin(uint64_t value) {
    burst_open = event_waits_on() && !dump_on();
    burst_value = value;
    burst_signals = ev_cpu_signals.load(std::memory_order_acquire);   // (noted at the look's start, published at its end: burst_end)
    for (const auto& [queue, q] : qruns) {
        if (q.waiting) burst_value = std::max(burst_value, q.value);
        if (!q.later.empty()) burst_value = std::max(burst_value, q.later.back().value);
    }
}
void finish_recording(uint64_t value);
void burst_end() {
    if (!burst_open) return;
    burst_open = false;
    std::lock_guard lk(replay_mu);
    if (rec_cur) finish_recording(burst_value);
    // ((Triforce, 11-22, SYNC-29) the signals this look began with are acted on and what they let on is recorded: published
    // only now, after finish_recording, and as noted at the look's START (a signal that came during the look is not covered)
    ev_cpu_settled.store(burst_signals, std::memory_order_release);
}

/// The recording being made: ended and submitted, the timeline signalled as far as no older submission is unfinished
void finish_recording(uint64_t value) {
    (void)value;
    Recording& r = *rec_cur;
    rec_cur = nullptr;
    end_pass(r.cmd);
    // ((Triforce) RX_VK_EVENT_BARRIER: the events' held writes before the write-backs, which copy their words to the game's memory)
    event_writes_flush(r.cmd, "barrier (events' held writes, before the recording's end)");
    // ((Triforce) the early tail: what its commands did, taken before the recording's own end adds its uniform updates; judged
    // once the textures' write-back is recorded, before the write-backs: tail_end)
    const bool tail = tail_on() && tl.rec == &r;
    const tail_early::Seen seen = tail ? tail_seen() : tail_early::Seen{};
    flush_ub_updates(r.cmd);
    const uint64_t baked = work_between();   // ((Triforce, P4) cmd_work.h: this thread's commands, and the queue's submits)
    texture_end_recording(r.cmd);
    if (tail) tail_end(r, seen, work_between() != baked);
    memory_end_submission(r.cmd);
    full_barrier(r.cmd, "barrier (recording end)");
    const uint64_t oldest = oldest_unfinished();
    const uint64_t at = oldest == UINT64_MAX ? done_max : std::min(done_max, oldest - 1);
    const bool signal = at > signaled;
    if (signal) signaled = at;
    submit_recording(r, signal, at);
}

// ---- (hookshot) the synchronous replay on the core kept for the replay ----
// With RX_VK_ASYNC off (the default) a submission is replayed on the thread that submits it, or on whichever thread goes on
// with a queue stopped at an event wait, and the core the host keeps free of the game's threads for the replay thread
// (host->reserved_cpus: hos_reserved_cpus, the last core of the fastest kind) had nothing on it. Now a thread runs there
// while it replays and takes a submission's capture, and goes back to its own processors after: every thread that replays,
// none by name; with RX_VK_ASYNC=1 the replay thread is there already. Ryzen 9 3900X, Kokiri Forest: see the PR.
// RX_VK_REPLAY_PIN=0: off. (Only preferring the core, as the thread's ideal processor with every processor allowed, gained
// nothing there: the pin is what helps)
bool async_on();
// (On Linux pthread_create inherits the calling thread's affinity, so win32_posix.c's thread_self and thread_entry
// apply process_affinity when a new thread registers via CreateThread or GetCurrentThread in SetThreadDescription,
// keeping helper threads made on first use inside a replay off the reserved core, as Windows does)
uint64_t replay_pin_mask() {
    static const uint64_t m = [] {
        const char* e = getenv("RX_VK_REPLAY_PIN");
        const uint64_t r = !(e && atoi(e) == 0) && host->reserved_cpus ? host->reserved_cpus() : 0;
        if (r) logf("vk: replays run on logical processors %#llx while they replay (RX_VK_REPLAY_PIN=0: off)", (unsigned long long)r);
        return r;
    }();
    return m;
}
// ---- the soft pin's processors (Triforce, 11-22, the performance audit's THREAD-09, after Source A's: replay_pin.h) ----
// The reserved core is kept from the game's threads, not from other programs': where another program's thread holds it, a
// thread pinned to it alone waits for it, ready to run. On a processor with cores of more than one kind the pin lets the
// thread also run on the fastest-kind cores among its own processors, prefers the reserved core (its ideal processor) and
// leaves out the core it is on, so that it moves at once. Windows only, as the pin is. tests/test_replay_pin_soft.py
// compiles what is between this line and the pin's thread-locals against Windows itself.
struct ReplayPinCpu {
    replay_pin::Kinds kinds;     // (the fastest kind of core of the calling thread's processor group, and whether there is another)
    uint64_t core_of[64] = {};   // (a logical processor's core: all of that core's logical processors)
};
const ReplayPinCpu& replay_pin_cpu() {
    static const ReplayPinCpu cpu = [] {
        ReplayPinCpu c;
#if defined(_WIN32)
        static uint64_t masks[256];
        static unsigned char classes[256];
        int n = 0;
        DWORD len = 0;
        GROUP_AFFINITY ga;
        const WORD group = GetThreadGroupAffinity(GetCurrentThread(), &ga) ? ga.Group : 0;
        if (GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &len) || GetLastError() != ERROR_INSUFFICIENT_BUFFER) return c;
        char* buf = (char*)malloc(len);
        if (buf && GetLogicalProcessorInformationEx(RelationProcessorCore, (SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*)buf, &len))
            for (DWORD at = 0; at < len && n < 256;) {
                const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX* e = (const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*)(buf + at);
                if (!e->Size) break;
                if (e->Relationship == RelationProcessorCore && e->Processor.GroupCount && e->Processor.GroupMask[0].Group == group) {
                    masks[n] = (uint64_t)e->Processor.GroupMask[0].Mask;
                    classes[n] = e->Processor.EfficiencyClass;
                    n++;
                }
                at += e->Size;
            }
        free(buf);
        c.kinds = replay_pin::kinds(masks, classes, n);
        for (int i = 0; i < n; i++)
            for (int lp = 0; lp < 64; lp++)
                if (masks[i] >> lp & 1) c.core_of[lp] = masks[i];
#endif
        return c;
    }();
    return cpu;
}
/// The calling thread's affinity in its processor group (0: not read)
uint64_t replay_pin_own() {
#if defined(_WIN32)
    GROUP_AFFINITY ga;
    return GetThreadGroupAffinity(GetCurrentThread(), &ga) ? (uint64_t)ga.Mask : 0;
#else
    return 0;
#endif
}
/// The logical processors of the core the calling thread is on now (0: not known)
uint64_t replay_pin_core_now() {
#if defined(_WIN32)
    const DWORD lp = GetCurrentProcessorNumber();
    return lp < 64 ? replay_pin_cpu().core_of[lp] : 0;
#else
    return 0;
#endif
}
/// The calling thread's ideal processor (-1: not read), and setting it (false: Windows refused)
int replay_pin_ideal_now() {
#if defined(_WIN32)
    PROCESSOR_NUMBER pn;
    return GetThreadIdealProcessorEx(GetCurrentThread(), &pn) ? (int)pn.Number : -1;
#else
    return -1;
#endif
}
bool replay_pin_set_ideal(int lp) {
#if defined(_WIN32)
    return lp >= 0 && SetThreadIdealProcessor(GetCurrentThread(), (DWORD)lp) != (DWORD)-1;
#else
    (void)lp;
    return false;
#endif
}
// ---- (the soft pin's processors end) ----
/// RX_VK_REPLAY_PIN_SOFT, replay_pin.h: the fastest-kind processors a soft pin may also use, 0 where the pin is strict. lab: the
/// lab's knob pinsoft too, which makes the pin soft in its phases on any processor (a thread that is pinned for good has no phases)
uint64_t replay_pin_soft(bool lab = true) {
    static const int mode = [] {
        const int m = replay_pin::mode(getenv("RX_VK_REPLAY_PIN_SOFT"));
        const ReplayPinCpu& c = replay_pin_cpu();
        if (replay_pin_mask())
            logf("vk: a replay's pin is %s: this processor has %s, its fastest on logical processors %#llx (RX_VK_REPLAY_PIN_SOFT=0: "
                 "the reserved core alone everywhere, 2: also the other fastest cores everywhere)",
                 c.kinds.fastest && replay_pin::soft(m, c.kinds.hybrid) ? "soft, the reserved core preferred" : "the reserved core alone",
                 c.kinds.hybrid ? "cores of more than one kind" : "one kind of core", (unsigned long long)c.kinds.fastest);
        return m;
    }();
    const ReplayPinCpu& c = replay_pin_cpu();
    return c.kinds.fastest && (replay_pin::soft(mode, c.kinds.hybrid) || (lab && lab_ab::on("pinsoft"))) ? c.kinds.fastest : 0;
}
thread_local int replay_pin_depth = 0;
thread_local DWORD_PTR replay_pin_prev = 0;
// ((Triforce, THREAD-09) the thread's own ideal processor while a soft pin has it on the reserved core; kIdealNone: not moved)
constexpr int kIdealNone = -1;
thread_local int replay_pin_ideal_prev = kIdealNone;
// ((Triforce) RX_VK_REPLAY_PRIO, replay_prio.h: the thread's own priority while the outermost pin has it raised; kPrioNone: not raised)
constexpr int kPrioNone = -1000;
thread_local int replay_prio_prev = kPrioNone;
struct ReplayPin {
    bool counted = false;
    ReplayPin() {
        if (async_on()) return;
        counted = true;
        if (replay_pin_depth++) return;   // (the outermost one: a submit's replay inside its capture's)
        if (const uint64_t m = replay_pin_mask()) {
            const uint64_t fast = replay_pin_soft(), own = fast ? replay_pin_own() : 0;
            if (!own) replay_pin_prev = SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)m);
            else {
                // ((Triforce, THREAD-09) soft, replay_pin.h: widened first, so that the reserved core is among the thread's
                // processors when it becomes its ideal one; then without the core it is on, so that it moves now)
                const uint64_t wide = replay_pin::wide(m, fast, own);
                const int ideal = replay_pin_ideal_now();
                if ((replay_pin_prev = SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)wide))) {
                    if (ideal >= 0 && replay_pin_set_ideal(replay_pin::ideal(m))) replay_pin_ideal_prev = ideal;
                    const uint64_t moved = replay_pin::moved(wide, m, replay_pin_core_now());
                    if (moved != wide) SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)moved);
                }
            }
        }
        // ((Triforce) raised while it replays, its own priority back after: replay_prio.h)
        if (const int want = replay_prio_level()) {
            const int now = GetThreadPriority(GetCurrentThread());
            if (replay_prio::raise(want, now) && SetThreadPriority(GetCurrentThread(), want)) replay_prio_prev = now;
        }
    }
    ~ReplayPin() {
        if (!counted || --replay_pin_depth) return;
        if (replay_prio_prev != kPrioNone) SetThreadPriority(GetCurrentThread(), replay_prio_prev), replay_prio_prev = kPrioNone;
        if (replay_pin_prev) SetThreadAffinityMask(GetCurrentThread(), replay_pin_prev), replay_pin_prev = 0;
        // ((Triforce, THREAD-09) after the affinity, which holds the old ideal processor again)
        if (replay_pin_ideal_prev != kIdealNone) replay_pin_set_ideal(replay_pin_ideal_prev), replay_pin_ideal_prev = kIdealNone;
    }
    ReplayPin(const ReplayPin&) = delete;
    ReplayPin& operator=(const ReplayPin&) = delete;
};

/// A submission's command buffers from command buffer cb (op p; null: its start) on, into recordings of its own,
/// submitted: true when it finished; false when it stopped at a wait not met (may_stop), its place kept in qruns.
/// memory_work: its memory work first (else done as it came)
bool run_submit(const uint64_t* handles, int n, uint64_t value, uint64_t queue, bool memory_work, int cb = 0,
                const uint8_t* p = nullptr, bool may_stop = false) {
    std::lock_guard lk(replay_mu);
    releases_apply_locked();   // ((Triforce, 11-22, MEM-85) RX_VK_RELEASE_QUEUE's releases, with no queue stopped: before this one's draws)
    ReplayPin pin;
    SlowWatch slow("submit");
    PROF(PROF_SUBMIT);
    struct FtSpan {   // (lab, RX_VK_FT)
        bool on;
        uint64_t v;
        ~FtSpan() { if (on) vk_ft("replay< value %llu", (unsigned long long)v); }
    } ft_span{vk_ft_on(), value};
    if (ft_span.on) vk_ft("replay> value %llu queue %#llx, %d handles%s", (unsigned long long)value, (unsigned long long)queue, n, p ? " (resumed)" : "");
    if (memory_work) {
        if (frame_submits.empty()) frame_first_value = value;
        frame_submits.emplace_back(handles, handles + std::max(n, 0));
        submit_memory_work(value);
    }
    if (burst_open && rec_cur) {   // (the burst's recording goes on: what the piece before did, done first)
        end_pass(rec_cur->cmd);
        full_barrier(rec_cur->cmd, "barrier (a burst's next submit start)");
        use_queue_state(queue);
    } else {
        const uint64_t tag = burst_open ? std::max(burst_value, value) : value;
        use_queue_state(queue);
        ub_prune(completed());
        rec_value_now = tag;
        ub_first_of_recording = ub_updates.size();
        Recording& first = begin_recording(tag);
        memory_begin_submission();
        memory_gpu_writes_begin();   // (RX_VK_UB_SNAPSHOT's guard: a submission's start, not a part's: maybe_split, tail_begin)
        full_barrier(first.cmd, "barrier (recording start)");
        rec_cur = &first, rec_cur_value = tag, rec_parts = 0, part_work = 0, part_end_wanted = false;
        // ((Triforce) tex_warm.h, RX_VK_TEX_WARM: a game's submit after a light frame (a loading screen): the textures the
        // game registered are made and uploaded here, in this recording, before the area's first frame asks for them all)
        if (memory_work && !p)   // (the heavier of the frame before and this frame so far: not in an area's first frame once it draws)
            texture_warm_step(std::max(last_frame_work.load(std::memory_order_relaxed), frame_work.load(std::memory_order_relaxed)));
    }
    VkCommandBuffer cmd = rec_cur->cmd;
    const uint8_t* stop = nullptr;
    // ((Triforce VR) RX_VK_XR_DOUBLE, Accurate stereo's test: a submission that drew the scene walked whole once more right
    // after itself (its clears, its scene, its lighting and the rest, in order) for the other eye, from the state it began with,
    // its scene cameras moved (xr_eye) and its signals, waits and counters left out (second_eye). One begun anew notes its state)
    static const bool xr_double_env = getenv("RX_VK_XR_DOUBLE") != nullptr;
    const bool xr_double = xr_double_env || vk_xr_accurate_shift() > 0.0f;
    static NvnState xr_began;
    static uint64_t xr_began_value = 0;
    if (xr_double && !p && cb == 0) {
        xr_began = *cur_state, xr_began_value = value, xr_eye.cb_scene = false;
    }
    // ((Triforce VR) Stereo Balanced: the frame before's camera moved onto this picture's eye, the eyes being drawn in turn)
    const float xr_prev = vk_xr_balanced_prev_shift();
    if (xr_prev != 0.0f) xr_eye.d = xr_prev, xr_eye.prev_only = true, xr_eye.on = true, xr_swaps_reset();
    if (xr_hold_on()) xr_swaps_reset(), xr_hold_swapping = false;   // ((Triforce VR) this submission's held cameras' copies, afresh
    for (; cb < n; cb++, p = nullptr) {
        if (!handles[cb]) continue;
        stop = replay_handle(cmd, p ? p : reinterpret_cast<const uint8_t*>(handles[cb]), may_stop);
        if (stop) break;
    }
    if (xr_prev != 0.0f) xr_eye.on = false, xr_eye.prev_only = false;
    if (xr_double && !stop && xr_began_value == value && xr_eye.cb_scene && xr_double_prepare()) {
        static NvnState again;
        again = xr_began;
        end_pass(rec_cur->cmd);
        full_barrier(rec_cur->cmd, "barrier (the other eye's walk)");
        vk_xr_second_eye(rec_cur->cmd, 1);   // (VR: the left eye's target copied apart, the right eye's scene kept apart)
        xr_eye.hits = 0, xr_eye.copies = 0, xr_eye.on = true, second_eye = true;
        xr_swaps_reset();
        VkCommandBuffer c2 = rec_cur->cmd;
        for (int k = 0; k < n; k++)
            if (handles[k]) replay(c2, again, reinterpret_cast<const uint8_t*>(handles[k]));
        second_eye = false, xr_eye.on = false, xr_hold_swapping = false;
        if (xr_probe_on()) xr_probe_walk_end();
        end_pass(rec_cur->cmd);
        vk_xr_second_eye(rec_cur->cmd, 0);
        full_barrier(rec_cur->cmd, "barrier (the other eye's walk done)");
        static int told;
        if (told++ % 60 == 0)
            logf("vk: xr double: submission %llu walked again for the other eye: %d command buffers, %d camera bindings swapped, %d "
                 "copies of their matrices moved", (unsigned long long)value, n, xr_eye.hits, xr_eye.copies);
    }
    if (stop) {
        QueueRun& q = qruns[queue];
        q.waiting = true;
        q.handles.assign(handles, handles + n);
        q.cb = cb, q.p = stop, q.value = value;
        if (st_stops++ < 12) {
            const nvn_p_wait_event w = wait_at(stop);
            logf("vk: submission %llu (queue %#llx) stopped at command buffer %d's wait for event %#llx %s %u (has %u)",
                 (unsigned long long)value, (unsigned long long)queue, cb, (unsigned long long)w.gpu,
                 w.mode == 0 ? "==" : ">=", w.value, event_value_in(ev_values, w.gpu));
        }
        if (st_stops % 6000 == 0) log_order_stats();
    } else {
        done_max = std::max(done_max, value);
        rec_open_values.push_back(value);
        if (queue && rec_timeline) rec_open_qvalues.push_back(value);   // (RX_VK_FENCE_POLL_FAST: value_queue has it: submit_q)
    }
    if (!burst_open) finish_recording(value);   // (a burst's: at its end)
    if (stop) return false;
    if (pushed.load() < value) pushed = value;
    st_submits++;
    if (!burst_open && dump_pending()) wait_value(value), dump_write();
    return true;
}
void do_submit(const uint64_t* handles, int n) {   // (RX_VK_ASYNC=0: on the submitting thread, in its order)
    run_submit(handles, n, ++q_values, 0, true);
}

/// A stopped queue on (forced: past the wait it stopped at), then its later submits, as far as their waits allow
void async_wait_done(uint64_t value);   // ((Triforce) async_rules.h: a submission handed to the replay thread replayed whole)
void resume_queue(uint64_t queue, bool forced) {
    QueueRun& q = qruns[queue];
    for (;;) {
        if (q.waiting) {
            // (hookshot) a wait for an event the CPU signals, met: the game wrote what this work reads after it submitted it,
            // up to the signal (OoT's presentation queue waits for its frame's data this way, 1 frame in 12 here). The
            // console's GPU reads memory after its wait; the capture taken at the submit had the frame before's: the fog and
            // exposure of the frame before, for a frame. A capture now, for what follows the wait. RX_VK_RESUME_CAPTURE=0: none
            const bool resume_capture = resume_capture_on();
            bool cpu_event = false;
            if (resume_capture && !forced) {
                std::lock_guard ek(ev_cpu_mu);
                cpu_event = cpu_events.count(wait_at(q.p).gpu) != 0;
            }
            if (cpu_event) {
                std::lock_guard lk(replay_mu);
                if (rec_cur) finish_recording(burst_open ? burst_value : q.value);   // (its mirrors synced again after)
                memory_capture_now(q.value, completed());
                st_resume_captures++;
            }
            q.waiting = false;
            std::vector<uint64_t> handles = std::move(q.handles);
            q.handles.clear();
            const uint8_t* from = forced ? op_next(q.p) : q.p;
            (forced ? st_forced_waits : st_resumed)++;
            const uint64_t resumed = q.value;   // (run_submit keeps the queue's place again when it stops: the value before)
            // (its wait: met, and its capture taken or not wanted: not stopped at again, NOP_WAIT_EVENT's met-wait stop)
            struct MetResumed {
                explicit MetResumed(const uint8_t* at) { met_resumed_at = at; }
                ~MetResumed() { met_resumed_at = nullptr; }
            } met_resumed{forced ? nullptr : from};
            if (!run_submit(handles.data(), (int)handles.size(), resumed, queue, false, q.cb, from, true)) return;
            async_wait_done(resumed);
            continue;
        }
        if (q.later.empty()) return;
        LaterSubmit s = std::move(q.later.front());
        q.later.pop_front();
        if (!run_submit(s.handles.data(), (int)s.handles.size(), s.value, queue, false, 0, nullptr, true)) return;
        async_wait_done(s.value);
    }
}
/// The stopped queues whose events are reached go on, until none can
void schedule() {
    for (bool moved = true; moved;) {
        moved = false;
        for (auto& [queue, q] : qruns)
            if (q.waiting && wait_met_at(q.p)) {
                resume_queue(queue, false);
                moved = true;
            }
    }
}
/// Every stopped queue on now (why: an index of st_forced): in turn as their waits allow; when all of them wait, the
/// oldest past its wait
void drain(int why) {
    if (oldest_unfinished() == UINT64_MAX) return;
    st_forced[why]++;
    st_stopped_max_ms = std::max(st_stopped_max_ms,
                                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - blocked_since).count());
    burst_begin(0);
    for (;;) {
        schedule();
        uint64_t best = UINT64_MAX, bq = 0;
        for (const auto& [queue, q] : qruns)
            if (q.blocked() && q.oldest() < best) best = q.oldest(), bq = queue;
        if (best == UINT64_MAX) break;
        resume_queue(bq, qruns[bq].waiting);
    }
    burst_end();
    update_blocked();
}

/// (Triforce-dev) A present on the replay thread, with the game a frame ahead: the stopped queues whose waits are met go
/// on, and only those stopped since the present before (the same submission still waiting: nothing but a present makes a
/// load's go) are made to go past their waits. What stopped since is mostly the NEXT frame's work, handed over early and
/// waiting for a signal that comes after this present: drain(0) made it go ahead of its signaller, ~11,000 waits gone
/// past in a 150 s Market walk against 0 on the submitting thread, and the 3D scene black for a frame now and then.
/// RX_VK_PRESENT_DRAIN=2
void drain_stale() {
    burst_begin(0);
    schedule();
    std::vector<uint64_t> stale;
    for (const auto& [queue, q] : qruns)
        if (q.blocked() && q.at_present == q.oldest()) stale.push_back(queue);
    if (!stale.empty()) {
        st_forced[0]++;
        for (;;) {
            schedule();
            uint64_t best = UINT64_MAX, bq = 0;
            for (const uint64_t queue : stale) {
                const QueueRun& q = qruns[queue];
                if (q.blocked() && q.oldest() < best) best = q.oldest(), bq = queue;
            }
            if (best == UINT64_MAX) break;
            resume_queue(bq, qruns[bq].waiting);
        }
    }
    for (auto& [queue, q] : qruns) q.at_present = q.blocked() ? q.oldest() : 0;
    burst_end();
    update_blocked();
}

// ---- (hookshot) the same on the submitting thread, the default. do_submit replayed each queue's submission as it came and went
// past every wait: 2 of 3 were not met. A lit pass waiting for another queue's work that had not been submitted yet read what
// that work makes before it was made, and for a frame lit surfaces came out black (a race with the game's threads: 3-9% of
// frames with frame generation off, less the less they overlapped). The stopped work goes on from whichever thread's submit or
// signal lets it, or a present, a wait for it, or hold_ms (sync_watch: nothing else may come while the game polls).
// RX_VK_SYNC_WAITS=0: as before ----
bool async_on();
/// RX_VK_PER_QUEUE_FENCES=0: a fence waits for every queue's work up to it, stopped work forced on, as before
bool per_queue_fences_off() {
    static const bool v = getenv("RX_VK_PER_QUEUE_FENCES") && atoi(getenv("RX_VK_PER_QUEUE_FENCES")) == 0;
    return v;
}
// sync_order_mu counts its sections: `entered` once a holder has it, `left` as it lets it go (both changed only by the holder, so
// entered - left is 1 while one is held, else 0). Every recording of the sync-waits replay (and so every write-back registration)
// is made inside such a section: submit_q, present, the drains and settles. A fast fence poll keeps the number of the section in
// progress as a ticket (order_ticket_take); a readback waits only until that section has left (order_ticket_wait), not for
// whichever replay holds the lock when it reads. See invalidate for why that is the order it needs
struct OrderMutex {
    std::mutex mu;
    std::atomic<uint64_t> entered{0}, left{0};
    std::atomic<const lock_census::Slot*> owner{nullptr};   // ((Triforce, THREAD-68) the holder, for the lock census; unset when it is off)
    void lock() {
        lock_census::lock(mu, owner, "sync_order_mu");   // (mu.lock(), as before, unless RX_VK_LOCK_CENSUS counts)
        entered.fetch_add(1, std::memory_order_seq_cst);
    }
    bool try_lock() {
        if (!lock_census::try_lock(mu, owner)) return false;
        entered.fetch_add(1, std::memory_order_seq_cst);
        return true;
    }
    void unlock();
};
OrderMutex sync_order_mu;   // (before replay_mu, always; all of the order's state: qruns, burst_*)
std::atomic<uint64_t> order_ticket{0};   // (the newest section a fast poll answered during; see order_ticket_take)
std::atomic<int> order_waiters{0};
std::mutex order_wait_mu;
std::condition_variable order_wait_cv;
void OrderMutex::unlock() {
    left.fetch_add(1, std::memory_order_seq_cst);   // (after the section's registrations: release)
    lock_census::unlocking(owner);
    mu.unlock();
    // (a readback waiting for this section: woken. Its waiters++ and this load are both seq_cst, as are this left++ and its
    // check, so either it sees left or this sees it waiting and the notify comes after it is in the wait: no lost wake-up)
    if (order_waiters.load(std::memory_order_seq_cst)) {
        { std::lock_guard lk(order_wait_mu); }
        order_wait_cv.notify_all();
    }
}
/// a fast poll: the section in progress now (0, or the one past the last that left: none to wait for), kept as the newest
/// ticket (a maximum: tickets of polls on other threads only make a readback wait longer, never shorter)
void order_ticket_take() {
    const uint64_t t = sync_order_mu.entered.load(std::memory_order_seq_cst);
    uint64_t cur = order_ticket.load(std::memory_order_relaxed);
    while (cur < t && !order_ticket.compare_exchange_weak(cur, t, std::memory_order_seq_cst, std::memory_order_relaxed)) {}
}
/// until the section of the newest ticket has left (at once when it has: two loads)
void order_ticket_wait() {
    const uint64_t t = order_ticket.load(std::memory_order_seq_cst);
    if (sync_order_mu.left.load(std::memory_order_acquire) >= t) return;
    std::unique_lock lk(order_wait_mu);
    order_waiters.fetch_add(1, std::memory_order_seq_cst);
    order_wait_cv.wait(lk, [t] { return sync_order_mu.left.load(std::memory_order_seq_cst) >= t; });
    order_waiters.fetch_sub(1, std::memory_order_seq_cst);
}
bool sync_waits_on() {
    static const bool v = !getenv("RX_VK_SYNC_WAITS") || atoi(getenv("RX_VK_SYNC_WAITS")) != 0;
    return v && event_waits_on() && !async_on() && !dump_on();
}
void sync_drain(int why) {
    if (!blocked_n.load()) return;
    std::lock_guard lk(sync_order_mu);
    drain(why);
    update_blocked();
}
/// (hookshot) The stopped queues whose waits are met go on; none is forced past its wait
void sync_settle() {
    if (!blocked_n.load()) return;
    std::lock_guard lk(sync_order_mu);
    burst_begin(0);
    schedule();
    burst_end();
    update_blocked();
}
// ((Triforce, 11-22, the performance audit's SYNC-29, after Source A's; settle_gate.h) A read's look at the stopped queues,
// through the gate where RX_VK_SETTLE_GATE says so: 1 the readback's look (RX_VK_RB_SETTLE's), 2 the texture sites' too. A
// gated site looks only while a queue is stopped and the CPU has signalled since the last look, or a stopped queue waits on
// an event read from guest memory; any other met wait was met by a signal in the stream, and the thread that replayed it
// looked before it let sync_order_mu go. Unset or 0: sync_settle() at every site, as before. The lab knobs settlegate and
// texgate are levels 1 and 2 in their phases
int settle_gate_level() {
    static const int env = [] {
        const int l = settle_gate::level(getenv("RX_VK_SETTLE_GATE"));
        if (l) logf("vk: RX_VK_SETTLE_GATE=%d: %s at the stopped queues only after a new CPU signal, or while one of them waits on an "
                    "event read from guest memory", l, l >= 2 ? "a readback and a texture's catch-up look" : "a readback looks");
        return l;
    }();
    return settle_gate::level_now(env, lab_ab::on("settlegate"), lab_ab::on("texgate"));
}
std::atomic<int64_t> st_settle_looks[settle_gate::kSites], st_settle_skips[settle_gate::kSites];
void sync_settle_at(int site) {
    const int what = settle_gate::decide(settle_gate_level(), site, blocked_n.load() != 0, ev_cpu_signals.load(std::memory_order_acquire),
                                         ev_cpu_settled.load(std::memory_order_acquire), ev_wait_in_memory.load(std::memory_order_acquire));
    if (what == settle_gate::kNothing) return;
    if (what == settle_gate::kSkip) {
        st_settle_skips[site].fetch_add(1, std::memory_order_relaxed);
        return;
    }
    st_settle_looks[site].fetch_add(1, std::memory_order_relaxed);
    sync_settle();
}
// A thread of the game's waiting, with a timeout that is not a poll's, for the GPU to finish recorded work of a queue none
// of whose work up to it is stopped (wait's part wait): counted in gpu_waiters while it waits, for sync_watch's hold
// (hold_gpu.h); its end noted, since the signal the stopped queues wait for follows the wait
struct GpuWaiter {
    const bool counted;
    explicit GpuWaiter(bool count) : counted(count) {
        if (counted) gpu_waiters.fetch_add(1, std::memory_order_acq_rel);
    }
    ~GpuWaiter() {
        if (!counted) return;
        gpu_wait_end_ns.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                  std::chrono::steady_clock::now().time_since_epoch()).count(), std::memory_order_release);
        gpu_waiters.fetch_sub(1, std::memory_order_acq_rel);
    }
};
/// sync_watch's question once queues have been stopped for held_ms, past hold_ms (sync_order_mu held, its thread only):
/// whether they are held on rather than made to go, hold_gpu.h: while a thread of the game's waits for the GPU on older work,
/// and for hold_ms after. RX_VK_HOLD_GPU_WAIT=0: never (made to go, as before); RX_VK_HOLD_GPU_MS: the bound (1000)
bool hold_gpu_holds(double held_ms) {
    static const bool on = !getenv("RX_VK_HOLD_GPU_WAIT") || atoi(getenv("RX_VK_HOLD_GPU_WAIT")) != 0;
    static const double most_ms = getenv("RX_VK_HOLD_GPU_MS") ? std::max(atof(getenv("RX_VK_HOLD_GPU_MS")), (double)hold_ms()) : 1000.0;
    static bool holding = false;
    static std::chrono::steady_clock::time_point stopped{};   // (the stop this hold is of: another one begins unheld)
    if (stopped != blocked_since) stopped = blocked_since, holding = false;
    const auto ns_of = [](std::chrono::steady_clock::time_point t) {
        return (int64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count();
    };
    const int64_t now_ns = ns_of(std::chrono::steady_clock::now());
    const bool gpu_wait = gpu_waiters.load(std::memory_order_acquire) > 0;
    const int64_t seen_ns = gpu_wait ? now_ns : gpu_wait_end_ns.load(std::memory_order_acquire);
    const double since_ms = (double)(now_ns - std::max(ns_of(blocked_since), seen_ns)) / 1e6;
    switch (hold_gpu::choose(on, gpu_wait, held_ms, since_ms, hold_ms(), most_ms)) {
    case hold_gpu::Choice::Wait: return true;
    case hold_gpu::Choice::Hold:
        if (!holding) {
            holding = true;
            const int64_t n = ++st_hold_gpu;
            if (n <= 8 || n % 50 == 0)
                logf("vk: stopped queues held past %d ms while a thread waits for the GPU: %lld times so far (%lld of them "
                     "made to go at %.0f ms)", hold_ms(), (long long)n, (long long)st_hold_gpu_forced.load(), most_ms);
        }
        return true;
    case hold_gpu::Choice::Force: break;
    }
    if (holding) st_hold_gpu_forced++;
    holding = false;
    return false;
}
// ((Triforce) RX_VK_SYNC_WATCH_EVENT=1 (off unless set): the watch wakes every millisecond for the whole run, to find nothing
// stopped nearly every time (measured elsewhere: 1.4 % of a core in a CPU profile of Hyrule Field). With the switch it sleeps
// until there is something for it:
// - nothing stopped: until update_blocked says a queue stopped (sync_watch_kick);
// - a queue stopped: until the CPU signals an event (event_signal_queued kicks it; ev_cpu_signals past ev_cpu_settled is a
//   look to take), or until hold_ms after the queues stopped (the rule below, as before). A queue stopping anew (blocked_gen)
//   is a new deadline: the timed wait is redone for it;
// - every millisecond, as before: with a queue stopped at an event whose value is guest memory's (ev_wait_in_memory: a plain
//   store meets it, nothing signals); after a look that found sync_order_mu taken, or whose signals were not all settled by
//   it; and past hold_ms (where hold_gpu_holds may hold the queues on while a thread waits for the GPU, and is asked again).
// hold_gpu_holds sees a wait for the GPU that began and ended between two looks by when it ended (gpu_wait_end_ns, which
// GpuWaiter stores already). No wake-up is lost: the kicks take the watch's lock, under which the watch tests before it
// sleeps. A signal made while nothing was stopped kicks nobody, and is seen when a queue then stops: event_signal_queued counts
// the signal, then (a full fence between) reads blocked_n; update_blocked stores blocked_n, then kicks, and the watch reads the
// count after that; one of the two sees the other. With the switch the order thread is sync_watch_by_event, which waits on no
// RX_VK_ORDER_WAKE event: the kicks take its place
bool watch_look_due() {
    return ev_wait_in_memory.load() || ev_cpu_settled.load() != ev_cpu_signals.load();
}
std::chrono::steady_clock::time_point watch_hold_until() {   // (a millisecond past hold_ms: the rule's `held > hold_ms` is then true)
    const auto since = std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::nanoseconds(blocked_since_ns.load()));
    // (in milliseconds' own 64-bit count: RX_VK_HOLD_MS may be large)
    return std::chrono::steady_clock::time_point(since) + std::chrono::milliseconds(hold_ms()) + std::chrono::milliseconds(1);
}
void sync_watch() {
    SetThreadDescription(GetCurrentThread(), L"mkw_vk order");
    // ((Triforce, 11-22, SYNC-59) the event a CPU signal wakes this thread with: auto-reset, not signalled)
    const HANDLE wake = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    order_wake_event.store(wake, std::memory_order_release);
    for (;;) {
        bool woken = false;
        if (wake && order_wake_on()) woken = WaitForSingleObject(wake, 1) == WAIT_OBJECT_0;   // (1 ms at most, as the sleep)
        else Sleep(1);
        if (!blocked_n.load()) continue;
        std::unique_lock lk(sync_order_mu, std::try_to_lock);
        if (!lk) continue;
        const int64_t resumed0 = st_resumed;
        burst_begin(0);   // (a signal from the CPU the thread that made it could not act on)
        schedule();
        burst_end();
        update_blocked();
        if (woken) st_wake_looks++, st_wake_resumes += st_resumed != resumed0;
        const double held = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - blocked_since).count();
        if (blocked_n.load() && held > hold_ms()) {
            if (hold_gpu_holds(held)) continue;   // (held on while a thread of the game's waits for the GPU on older work: hold_gpu.h)
            drain(3);
            update_blocked();
        }
    }
}
/// ((Triforce) RX_VK_SYNC_WATCH_EVENT=1: the order thread's loop in place of sync_watch's (submit_q starts one or the other).
/// Its look is sync_watch's own (keep the two in step); only what it waits on before a look differs: see above
void sync_watch_by_event() {
    SetThreadDescription(GetCurrentThread(), L"mkw_vk order");
    bool poll = false;   // (the next look in a millisecond, as before, not at the next kick)
    for (;;) {
        if (!poll) {
            OrderWatch& w = order_watch();
            std::unique_lock wk(w.mu);
            if (!blocked_n.load()) {
                st_watch_waits[0].fetch_add(1, std::memory_order_relaxed);
                w.cv.wait(wk, [] { return blocked_n.load() != 0; });
            }
            const uint64_t gen = blocked_gen.load();
            if (!watch_look_due()) {
                st_watch_waits[1].fetch_add(1, std::memory_order_relaxed);
                w.cv.wait_until(wk, watch_hold_until(),
                                [gen] { return !blocked_n.load() || watch_look_due() || blocked_gen.load() != gen; });
                if (blocked_gen.load() != gen && !watch_look_due()) continue;   // (stopped anew: that one's deadline)
            }
        } else {
            st_watch_waits[2].fetch_add(1, std::memory_order_relaxed);
            Sleep(1);
        }
        poll = false;
        if (!blocked_n.load()) continue;
        std::unique_lock lk(sync_order_mu, std::try_to_lock);
        if (!lk) {
            poll = true;
            continue;
        }
        st_watch_looks.fetch_add(1, std::memory_order_relaxed);
        burst_begin(0);   // (a signal from the CPU the thread that made it could not act on)
        schedule();
        burst_end();
        update_blocked();
        const double held = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - blocked_since).count();
        if (blocked_n.load() && held > hold_ms()) {
            if (hold_gpu_holds(held)) {   // (held on while a thread of the game's waits for the GPU on older work: hold_gpu.h)
                poll = true;              // (asked again in a millisecond, as sync_watch does)
                continue;
            }
            drain(3);
            update_blocked();
        }
        // (still stopped, at a wait on guest memory's value, with signals this look did not settle, or past hold_ms: looked at
        // again in a millisecond)
        poll = blocked_n.load() && (watch_look_due() || std::chrono::steady_clock::now() >= watch_hold_until());
    }
}

/// A submit on the replay thread: replayed as far as its waits allow, or (its queue stopped) after its queue's
void submit_job(std::vector<uint64_t>& handles, uint64_t value, uint64_t queue) {
    // ((Triforce) RX_VK_BATCH=parts: what this submit's replay held goes to the queue when it returns)
    struct Depth {
        Depth() { submit_depth++; }
        ~Depth() {
            if (!--submit_depth && batch_way() == barrier_rules::Batch::Parts) queue_flush_for(FR_OTHER);
        }
    } depth;
    const bool may_stop = event_waits_on() && !dump_on();
    if (!may_stop) drain(2);
    auto it = qruns.find(queue);
    if (it != qruns.end() && it->second.blocked()) {   // (its memory work now, in the order of the submits)
        std::lock_guard lk(replay_mu);
        if (frame_submits.empty()) frame_first_value = value;
        frame_submits.emplace_back(handles);
        submit_memory_work(value);
        it->second.later.push_back({std::move(handles), value});
        return;
    }
    if (may_stop) burst_begin(value);   // (its piece and what it lets on: one recording)
    if (run_submit(handles.data(), (int)handles.size(), value, queue, true, 0, nullptr, may_stop)) async_wait_done(value);
    schedule();   // (what it signalled may let the stopped ones on)
    burst_end();
}
uint64_t get_replayed() {
    queue_flush_poll();
    const uint64_t hold = replayed_hold.load();
    return hold ? std::min(hold, completed()) : completed();
}
/// (hookshot) Waits for the recording submission value f (or the recording of value f) was finished in, on the recordings'
/// timeline: true when that recording is known (the result in *ok), false when it is not (f not finished yet)
bool wait_recorded(uint64_t f, uint64_t timeout_ns, int* ok) {
    if (!rec_timeline || per_queue_fences_off()) return false;
    GpuWaitTimer gwt(timeout_ns ? "wait_recorded" : "wait_recorded (poll)", f);
    uint64_t seq = 0;
    {
        std::lock_guard mk(rec_map_mu);
        auto it = value_rec.find(f);
        if (it == value_rec.end()) return false;
        seq = it->second;
    }
    // ((Triforce) RX_VK_PEND_HELD: a recording the recordings' timeline has passed is done: no flush, no wait)
    uint64_t rec_done = 0;
    if (pend_held_on() && vkGetSemaphoreCounterValue(dev.device, rec_timeline, &rec_done) == VK_SUCCESS && rec_done >= seq) {
        *ok = 1;
        wait_rec_result = VK_SUCCESS;
        return true;
    }
    // (a batched submit holds its recordings' signal until the batch goes out: the readback wait in invalidate came here
    // without a flush, and the job that waited held up the main thread, so nothing flushed it: the load hang on RADV)
    queue_flush_for(FR_WAIT);
    VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    wi.semaphoreCount = 1;
    wi.pSemaphores = &rec_timeline;
    wi.pValues = &seq;
    const VkResult res = vkWaitSemaphores(dev.device, &wi, timeout_ns);
    *ok = res == VK_SUCCESS;
    wait_rec_result = res;
    const bool lost = res == VK_ERROR_DEVICE_LOST;   // (said as a lost device, not by vk_timeline_wait as a wait that timed out)
    if (lost) wait_lost("a wait for recording", seq);
    return true;
}
/// ((Triforce, 11-27) RX_VK_RB_REC_END: a readback's wait for its write-back ends at the LAST part of the recording that writes it
/// back, not the first (wb_rec_wait.h readback_wait: the exposure meter read as 0 between a recording's parts, the brightness
/// flashes). On unless =0, read once. ((Triforce, 11-29, the owner's decision) Unset, 3 where a submission's parts end at the
/// game's render passes (pass_end_parts: NVIDIA's driver's default, or Threaded rendering): their first part is ~32 draws, and
/// mode 2's wait for it read a later part's result a frame late, the picture's brightness pulsing with the camera moving
/// (docs/development.md's RX_VK_RB_REC_END row); else 2
int rb_rec_end_mode() {
    static const int v = [] {
        namespace wr = ::mkwvk::wb_rec_wait;
        const char* e = getenv("RX_VK_RB_REC_END");
        const bool parts = pass_end_parts_on();
        const int m = wr::rec_end_mode(e, parts ? wr::kRecEndRange : wr::kRecEndCpuWritten);
        logf("vk: a readback waits for %s (RX_VK_RB_REC_END=%d%s; =0: the first part, as before; =1: the last part, every readback, "
             "as 0.8.5; =2, the default with counted parts: the last part where the CPU writes the range after reading it; =3, the "
             "default where the parts end at the game's render passes: 2, and a range the CPU only reads at the part that copied it "
             "back)",
             m == wr::kRecEndAll ? "the last part of the recording that writes it back"
             : m == wr::kRecEndCpuWritten ? "the last part of the recording that writes it back where the CPU writes the range, else the first part"
             : m == wr::kRecEndRange ? "the last part of the recording that writes it back where the CPU writes the range, else the part "
                                       "that copied the range back"
             : "the first part of the recording that writes it back, as before",
             m, e && *e ? "" : parts ? ", the default where the parts end at the game's render passes" : ", the default");
        return m;
    }();
    return v;
}
bool rb_rec_end_on() { return rb_rec_end_mode() != ::mkwvk::wb_rec_wait::kRecEndOff; }
std::atomic<int64_t> st_rb_cpu_ranges{0};   // ((Triforce, 11-28) readbacks the last-part rule took, the CPU writing their range)
/// ((Triforce, 11-28) whether this readback takes the last-part rule (wb_rec_wait.h rec_end_applies); ((11-29)) else *range:
/// whether it waits for its range's part (range_applies, RX_VK_RB_REC_END=3), not the first part
bool rb_rec_end_for(uint64_t guest, uint64_t size, bool* range) {
    namespace wr = ::mkwvk::wb_rec_wait;
    const int m = rb_rec_end_mode();
    const bool cpu = (m == wr::kRecEndCpuWritten || m == wr::kRecEndRange) && memory_rb_cpu_written(guest, size);
    *range = wr::range_applies(m, cpu);
    if (cpu) {
        st_rb_cpu_ranges.fetch_add(1, std::memory_order_relaxed);
        static std::mutex lm;
        static std::unordered_set<uint64_t> told;   // (the first 24 ranges that took it, once each)
        std::lock_guard lk(lm);
        if (told.size() < 24 && told.insert(guest).second)
            logf("vk: readback %#llx +%#llx: the CPU writes it after reading it: it waits for its writer's last part (RX_VK_RB_REC_END=2)",
                 (unsigned long long)guest, (unsigned long long)size);
    }
    return wr::rec_end_applies(m, cpu);
}
std::atomic<int64_t> st_rb_went_on{0}, st_rb_went_on_ns{0};   // ((Triforce, 11-27) readbacks whose writer's recording went on past a part)
// ((Triforce, 11-29) RX_VK_RB_REC_END=3: the read-only readbacks that waited for their range's part, and those whose part came
// after the recording's first part (what the first part's wait read a part early: a frame late))
std::atomic<int64_t> st_rb_range{0}, st_rb_range_later{0}, st_rb_range_ns{0};
/// ((Triforce, 11-27) A readback's wait for write-back value v on the recordings' timeline, by the rule (rb_rec_end_on): true when
/// the writer's recording is known (the result in *ok, as wait_recorded), false when it is not (the caller's fallback).
/// ((11-29)) range: a range the CPU only reads, at the part that copied it back (wb_rec_wait.h readback_range_wait, mode 3)
bool readback_rec_wait(uint64_t v, uint64_t guest, uint64_t size, int* ok, bool range) {
    if (!rec_timeline || per_queue_fences_off()) return false;
    struct Calls {
        uint64_t v, guest, size;
        // ((Triforce, 11-28) the part whose write-back last covered the read's range (vk_memory.cpp), for an early tail's reads
        uint64_t range_seq() { return memory_wb_part_seq(guest, size, v); }
        uint64_t first_part() {
            std::lock_guard mk(rec_map_mu);
            const auto it = value_rec.find(v);
            return it == value_rec.end() ? 0 : it->second;
        }
        ::mkwvk::wb_rec_wait::Parts::Entry look() {
            std::lock_guard mk(rec_map_mu);
            return rec_parts_by_value.of(v);
        }
        int rec_wait(uint64_t seq) {   // (as wait_recorded: done on the timeline already, no flush; else flushed, then waited)
            uint64_t rec_done = 0;
            if (pend_held_on() && vkGetSemaphoreCounterValue(dev.device, rec_timeline, &rec_done) == VK_SUCCESS && rec_done >= seq)
                return 0;
            queue_flush_for(FR_WAIT);
            VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
            wi.semaphoreCount = 1;
            wi.pSemaphores = &rec_timeline;
            wi.pValues = &seq;
            const VkResult res = vkWaitSemaphores(dev.device, &wi, UINT64_MAX);
            wait_rec_result = res;
            // (said as a lost device, as wait_recorded says it; the next submit or the GPU hang watch ends the game, as there)
            const bool lost = res == VK_ERROR_DEVICE_LOST;
            if (lost) wait_lost("a readback's wait for recording", seq);
            return res == VK_SUCCESS ? 0 : 2;
        }
        void flush() { queue_flush_for(FR_WAIT); }
        int slice() {
            VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
            wi.semaphoreCount = 1;
            wi.pSemaphores = &timeline;
            wi.pValues = &v;
            const VkResult res = vkWaitSemaphores(dev.device, &wi, ::mkwvk::wb_rec_wait::kSliceNs);
            return res == VK_SUCCESS ? 0 : res == VK_TIMEOUT ? 1 : 2;
        }
    } calls{v, guest, size};
    GpuWaitTimer gwt("readback_rec_wait", v);
    const auto t0 = std::chrono::steady_clock::now();
    // ((Triforce, 11-28, diagnostic) RX_VK_LOG_RB_RANGE=1: the first 60 waits past a part, with the recording's entry and the
    // range's part before and after, and what ended them)
    static const bool rb_log = getenv("RX_VK_LOG_RB_RANGE") != nullptr;
    const ::mkwvk::wb_rec_wait::Parts::Entry e0 = rb_log ? calls.look() : ::mkwvk::wb_rec_wait::Parts::Entry{};
    const uint64_t rs0 = rb_log ? calls.range_seq() : 0;
    const ::mkwvk::wb_rec_wait::ReadbackWait r =
        range ? ::mkwvk::wb_rec_wait::readback_range_wait(calls) : ::mkwvk::wb_rec_wait::readback_wait(rb_rec_end_on(), calls);
    if (range && r.known) {
        const uint64_t first = calls.first_part(), rs = calls.range_seq();
        st_rb_range.fetch_add(1, std::memory_order_relaxed);
        if (rs > first) st_rb_range_later.fetch_add(1, std::memory_order_relaxed);
        st_rb_range_ns.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(),
                                 std::memory_order_relaxed);
    }
    if (rb_log && r.went_on) {
        static std::atomic<int> told{0};
        if (told.fetch_add(1) < 60) {
            const ::mkwvk::wb_rec_wait::Parts::Entry e1 = calls.look();
            logf("vk: rb range: v %llu %#llx +%#llx: at the read part %llu ended %d scene_part %llu scene_seq %llu range %llu; "
                 "after %.2f ms part %llu ended %d scene_part %llu scene_seq %llu range %llu, slices %lld",
                 (unsigned long long)v, (unsigned long long)guest, (unsigned long long)size, (unsigned long long)e0.seq,
                 (int)e0.ended, (unsigned long long)e0.scene_part, (unsigned long long)e0.scene_seq, (unsigned long long)rs0,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), (unsigned long long)e1.seq,
                 (int)e1.ended, (unsigned long long)e1.scene_part, (unsigned long long)e1.scene_seq,
                 (unsigned long long)calls.range_seq(), (long long)r.slices);
        }
    }
    if (!r.known) return false;
    *ok = r.ok ? 1 : 0;
    if (r.went_on)
        st_rb_went_on.fetch_add(1, std::memory_order_relaxed),
            st_rb_went_on_ns.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(),
                                       std::memory_order_relaxed);
    return true;
}
// ((Triforce, 11-27) The three below are invalidate's new lines, kept out of it: the renderer's play profile matches a function
// by a hash of its control flow (if, ?:, !, &&, ||), and an `if` or `?:` added in invalidate (or `!` in submit_recording's
// note) left both at plain -O2, invalidate's ~460,000 calls a benchmark run among them. A call in place of a call keeps it.
/// A readback's wait on the recordings' timeline: by the rule (readback_rec_wait), or the first part as before (wait_recorded)
bool readback_recorded_wait(uint64_t v, uint64_t guest, uint64_t size, int* ok) {
    bool range = false;
    if (rb_rec_end_for(guest, size, &range)) return readback_rec_wait(v, guest, size, ok, false);
    return range ? readback_rec_wait(v, guest, size, ok, true) : wait_recorded(v, UINT64_MAX, ok);
}
/// RX_VK_LOG_READBACK_ZERO's line, with the writer's recording now: its first part (the old wait's), its newest part and
/// whether that ended it, and the recordings' timeline (a read between the parts waited for the first alone)
void readback_zero_line(long long presents, uint64_t gpu, uint64_t size, uint64_t fence, uint64_t v, int behind, int waited) {
    uint64_t first = 0, rec_done = 0;
    ::mkwvk::wb_rec_wait::Parts::Entry e;
    {
        std::lock_guard mk(rec_map_mu);
        const auto it = value_rec.find(v);
        if (it != value_rec.end()) first = it->second;
        e = rec_parts_by_value.of(v);
    }
    if (rec_timeline) vkGetSemaphoreCounterValue(dev.device, rec_timeline, &rec_done);
    logf("vk: readback zero %lld %#llx +%#llx: all 0 where it was not at its last readback (fence %llu, GPU done %llu, "
         "its write-back %llu, the replay behind %d, waited %d; its recording's first part %llu, newest %llu%s, "
         "recordings done %llu)", presents, (unsigned long long)gpu, (unsigned long long)size, (unsigned long long)fence,
         (unsigned long long)completed(), (unsigned long long)v, behind, waited, (unsigned long long)first,
         (unsigned long long)e.seq, e.ended ? " (ended)" : " (goes on)", (unsigned long long)rec_done);
}
/// The 3000-readback line's count of the readbacks whose writer's recording went on past the part first found (the old wait
/// ended there)
void readback_went_on_line() {
    const int64_t cpu = st_rb_cpu_ranges.exchange(0);
    if (const int64_t on = st_rb_went_on.exchange(0))
        logf("vk: readbacks of GPU results: %lld of them found their writer's recording going on past a part and waited for "
             "its last part, %.2f ms each; %lld took the rule, the CPU writing their range (RX_VK_RB_REC_END=0: the first part, as before)",
             (long long)on, st_rb_went_on_ns.exchange(0) / (double)on / 1e6, (long long)cpu);
    else if (cpu)
        logf("vk: readbacks of GPU results: %lld took the last-part rule, the CPU writing their range; none waited past a part", (long long)cpu);
    // ((Triforce, 11-29) RX_VK_RB_REC_END=3's read-only ranges)
    if (const int64_t n = st_rb_range.exchange(0))
        logf("vk: readbacks of GPU results: %lld read-only ranges waited for the part that copied them back, %.3f ms each; %lld of "
             "those parts came after the recording's first part (the first part's wait read them a frame late; RX_VK_RB_REC_END=2: "
             "the first part)",
             (long long)n, st_rb_range_ns.exchange(0) / (double)n / 1e6, (long long)st_rb_range_later.exchange(0));
}
// ((Triforce, 11-22, the performance audit's SYNC-122, after Source B's) A readback whose write-back is not recorded yet
// (wait_recorded said so: its writer is still being recorded, or stopped at an event wait). It waited on the submissions'
// timeline with no bound and never looked again: recorded and done a moment later, the read still waited for every older
// stopped submission. Counted always (how many, how long: the 3000-readback line). With RX_VK_WB_WAIT_REC=1 or 2
// (wb_rec_wait.h fallback_wait) it waits in 1 ms slices and looks the recording up between them: 1 ends the wait with that
// recording, as vk_timeline_wait does, with no overall bound (the read needs its bytes); 2 ends where the old wait ends and
// counts the part after the recording was done, what 1 would not have waited. Unset: the one wait it was (wait_value).
// by_recording: the caller waits by recordings at all (not with RX_VK_PER_QUEUE_FENCES=0 or RX_VK_SYNC_WAITS=0)
std::atomic<int64_t> st_rb_fb{0}, st_rb_fb_ns{0}, st_rb_fb_held{0}, st_rb_fb_held_ns{0}, st_rb_fb_at_rec{0};
bool replay_behind();
/// ((Triforce) RX_VK_DIRECT_WB=1, vk_memory.cpp memory_direct_wb; off unless set) wait_value for a read's write-back, which
/// keeps the rule above (no bound in time: the read needs its bytes) and ends only where no bytes can come any more. A value
/// noted for a recording that carries no signal of its own (a present's interpolation recording, begun with the next value) is
/// reached only when the game submits again; a game thread that waits for it here before it submits waits for ever (the other
/// tree's Steam Deck stopped so right after a save's load, its timeline one short of the value with everything submitted and
/// the GPU idle; it gave the wait 250 ms, which also cuts a wait whose bytes are on their way). Here the wait goes in slices,
/// and between them it looks whether anything is left that could signal the timeline: work handed over and not replayed, a
/// queue stopped at an event wait, a replay in progress (replay_mu), submits held, or a recording the GPU has not finished
/// (the recordings' timeline short of rec_seq). With none of that, twice in a row, every write the GPU will make without
/// another submit is in memory: the read goes on. False: ended so
bool wait_value_while_coming(uint64_t v) {
    if (!rec_timeline) {
        wait_value(v);
        return true;
    }
    for (int idle = 0;;) {
        queue_flush_for(FR_VALUE);
        VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
        wi.semaphoreCount = 1;
        wi.pSemaphores = &timeline;
        wi.pValues = &v;
        if (vkWaitSemaphores(dev.device, &wi, 20000000ull) != VK_TIMEOUT) return true;   // (reached, or an error: as wait_value)
        bool quiet = !replay_behind();
        if (quiet) {
            std::unique_lock lk(replay_mu, std::try_to_lock);   // (not held: no submission is being replayed now)
            quiet = lk.owns_lock() && !replay_behind();
            if (quiet) {
                queue_flush();   // (what a replay left held since the flush above)
                uint64_t done = 0;
                quiet = vkGetSemaphoreCounterValue(dev.device, rec_timeline, &done) == VK_SUCCESS && done >= rec_seq;
            }
        }
        idle = quiet ? idle + 1 : 0;
        if (idle < 2 || completed() >= v) continue;
        static std::atomic<int> logged{0};
        if (logged++ < 8)
            logf("vk: a readback's wait for write-back %llu ended with nothing left that could bring it (done %llu, pushed %llu, "
                 "handed out %llu, %llu recordings all finished): read as memory holds it (RX_VK_DIRECT_WB)",
                 (unsigned long long)v, (unsigned long long)completed(), (unsigned long long)pushed.load(),
                 (unsigned long long)q_values.load(), (unsigned long long)rec_seq);
        return false;
    }
}
void readback_fallback_wait(uint64_t v, bool by_recording) {
    namespace wr = ::mkwvk::wb_rec_wait;
    struct Calls {
        uint64_t v;
        std::chrono::steady_clock::time_point t0;
        void plain() { wait_value(v); }
        void flush() { queue_flush_for(FR_VALUE); }
        uint64_t lookup() {
            std::lock_guard mk(rec_map_mu);
            return fin_rec.of(v);
        }
        int rec_wait(uint64_t seq) {
            queue_flush_for(FR_WAIT);   // (registered and held since the look: as wait_recorded)
            VkSemaphoreWaitInfo ri{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
            ri.semaphoreCount = 1;
            ri.pSemaphores = &rec_timeline;
            ri.pValues = &seq;
            return vkWaitSemaphores(dev.device, &ri, UINT64_MAX) == VK_SUCCESS ? 0 : 2;
        }
        bool rec_done(uint64_t seq) {
            uint64_t done = 0;
            return vkGetSemaphoreCounterValue(dev.device, rec_timeline, &done) == VK_SUCCESS && done >= seq;
        }
        int slice() {
            VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
            wi.semaphoreCount = 1;
            wi.pSemaphores = &timeline;
            wi.pValues = &v;
            const VkResult res = vkWaitSemaphores(dev.device, &wi, wr::kSliceNs);
            return res == VK_SUCCESS ? 0 : res == VK_TIMEOUT ? 1 : 2;
        }
        int64_t now() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(); }
    } calls{v, std::chrono::steady_clock::now()};
    // ((Triforce) RX_VK_DIRECT_WB=1: the one wait it was, ended once nothing is left that could bring the value)
    if (memory_direct_wb() && !wr::fallback_sliced(wb_wait_rec_mode(), by_recording && rec_timeline != VK_NULL_HANDLE)) {
        wait_value_while_coming(v);
        st_rb_fb.fetch_add(1, std::memory_order_relaxed), st_rb_fb_ns.fetch_add(calls.now(), std::memory_order_relaxed);
        return;
    }
    const wr::FallbackResult r = wr::fallback_wait(wb_wait_rec_mode(), by_recording && rec_timeline != VK_NULL_HANDLE, calls);
    st_rb_fb.fetch_add(1, std::memory_order_relaxed), st_rb_fb_ns.fetch_add(r.total_ns, std::memory_order_relaxed);
    if (r.at_recording) st_rb_fb_at_rec.fetch_add(1, std::memory_order_relaxed);
    if (const int64_t held = wr::fallback_held_ns(r)) {
        st_rb_fb_held.fetch_add(1, std::memory_order_relaxed), st_rb_fb_held_ns.fetch_add(held, std::memory_order_relaxed);
        stall_ct.wb_held_by_ns[wr::kReadback].fetch_add(held, std::memory_order_relaxed);
    }
}
uint64_t fence();
/// (hookshot) A fence of one queue (nvnQueueFenceSync): the value of that queue's last submission
bool async_unforced();
uint64_t fence_q_async(uint64_t queue);
bool async_wait_step(uint64_t f);
uint64_t fence_q(uint64_t queue) {
    if (async_unforced() && queue && !per_queue_fences_off()) return fence_q_async(queue);
    if (async_on() || !sync_waits_on() || per_queue_fences_off() || !queue) return fence();
    std::lock_guard lk(sync_order_mu);
    auto it = q_last.find(queue);
    return it != q_last.end() ? it->second : fence();
}
int wait(uint64_t f, uint64_t timeout_ns) {
    if (completed() >= f) return 1;
    queue_flush_for(FR_WAIT, timeout_ns);   // ((Triforce) RX_VK_RECORDER_PARTS: the parts waited for within the wait's time; a poll: not)
    // (Triforce, 11-14) the replay thread, nothing forced: the fence's own work, on the recordings' timeline once the replay
    // thread has recorded it whole; until then the wait looks again each time a job of the thread's ends. As below for the
    // submitting thread's replay: not the other queues' stopped work, which the timeline's value waits for
    if (async_unforced() && !per_queue_fences_off()) {
        const auto t0 = std::chrono::steady_clock::now();
        for (;;) {
            if (completed() >= f) return 1;
            const uint64_t waited = (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
            int ok = 0;
            if (wait_recorded(f, timeout_ns > waited ? timeout_ns - waited : 0, &ok)) return ok;
            if (waited >= timeout_ns) return 0;
            if (!async_wait_step(f)) break;   // (not a value the replay thread still has to record: the timeline's, below)
        }
    }
    // RX_VK_FENCE_POLL_FAST: a poll (timeout 0) of a fence whose submission was finished whole on its queue skips sync_order_mu
    // below, held by submit_q / present for whole replays. The answer is the locked path's: (1) "mine" is true for such a value:
    // a queue's submissions run in order, so one finished whole has no unfinished one of its queue at or below it, and
    // value_queue has it (submitted on a queue, fewer than 8000 values since: value_queue keeps the last 8192); being finished
    // never reverts, so the lock would only have made the same decision later; (2) then wait_recorded(f) as there, under
    // rec_map_mu, which the mark is set under. Only a poll: a wait with a timeout keeps the locked path. Any other case (not
    // marked, an older value, a slot reused by a newer one) takes the locked path. The lock also ordered the poll after the
    // replay in progress, which the CPU's readbacks of GPU results need: the ticket keeps that order (invalidate)
    if (!timeout_ns && fence_poll_fast_on() && !async_on() && sync_waits_on() && !per_queue_fences_off() &&
        whole_val[f & (kWholeSlots - 1)].load(std::memory_order_acquire) == f && f + 8000 > q_values.load()) {
        int ok = 0;
        order_ticket_take();   // (the section the lock would have waited for; see invalidate)
        if (wait_recorded(f, 0, &ok)) return ok;
    }
    // (hookshot) a fence of one queue whose work up to it is recorded whole (none of it stopped): that work, not the other
    // queues' stopped work the timeline above waits for (which a wait for it forced past its waits after RX_VK_WAIT_HOLD_US)
    if (!async_on() && sync_waits_on() && !per_queue_fences_off()) {
        bool mine = false;
        {
            std::lock_guard lk(sync_order_mu);
            auto it = value_queue.find(f);
            if (it != value_queue.end()) {
                auto q = qruns.find(it->second);
                mine = q == qruns.end() || !q->second.blocked() || q->second.oldest() > f;
            }
        }
        int ok = 0;
        if (mine) {
            GpuWaiter waiting(timeout_ns > 1000000);   // (a wait for the GPU, not a poll: sync_watch holds the stopped queues meanwhile)
            if (wait_recorded(f, timeout_ns, &ok)) return ok;
        }
    }
    // (a wait that needs stopped work: another queue's submit usually lets that on in a moment. Forced at once, as the main thread
    // waits ~15 times a second, 69000 waits went past in five minutes, and each one that mattered was a black frame.
    // RX_VK_WAIT_HOLD_US: how long the waiter gives it. A wait for older work than the stopped ones needs nothing of them)
    if (timeout_ns && !async_on() && blocked_n.load()) {
        static const int64_t hold_ns = (getenv("RX_VK_WAIT_HOLD_US") ? atoll(getenv("RX_VK_WAIT_HOLD_US")) : 3000) * 1000;
        // ((Triforce, 11-22, the performance audit's THREAD-11, after Source B's: wait_hold.h) The hold is counted. With
        // RX_VK_WAIT_HOLD_PAUSE_US set, a gap of PAUSEs stands between two looks instead of a yield, and the order lock is
        // taken only when a section of it has left since this waiter asked (what it asks changes only inside such sections) or
        // while a signal of the CPU's is queued (ev_cpu_any: it reaches the order without a section, and a section acts on it).
        // The fence's own value is read at every look either way. 0, the default: a yield a look and the lock at each, as before)
        const int64_t pause_ns = wait_hold_pause_ns();
        const auto t0 = std::chrono::steady_clock::now();
        const auto since = [t0] { return (int64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(); };
        int64_t looks = 0, locks = 0;
        uint64_t seen_left = 0;
        bool asked = false, needs = true;
        wait_hold::End end = wait_hold::kLetOn;
        for (;;) {
            queue_flush_for(FR_WAIT, 0);   // ((Triforce) RX_VK_RECORDER_PARTS: a look: no wait for the parts)
            looks++;
            if (completed() >= f) {
                end = wait_hold::kMet;
                break;
            }
            if (wait_hold::takes_lock(pause_ns, asked, seen_left, sync_order_mu.left.load(std::memory_order_acquire),
                                      ev_cpu_any.load(std::memory_order_acquire))) {
                std::lock_guard lk(sync_order_mu);
                // ((Triforce, 11-22, SYNC-59) a signal of the CPU's is pending: the stopped queues whose waits it met go on
                // now, on this thread, which waits for them anyway; as sync_settle, none forced)
                if (ev_cpu_any.load(std::memory_order_acquire) && order_wake_on()) {
                    const int64_t resumed0 = st_resumed;
                    burst_begin(0);
                    schedule();
                    burst_end();
                    update_blocked();
                    st_wake_looks++, st_wake_resumes += st_resumed != resumed0;
                }
                needs = oldest_unfinished() <= f;
                seen_left = sync_order_mu.left.load(std::memory_order_relaxed);   // (inside this section: one more once it has left)
                asked = true, locks++;
            }
            if (!needs) break;
            const int64_t waited = since();
            if ((uint64_t)waited >= timeout_ns) {   // (sync_watch's, past hold_ms)
                end = wait_hold::kTimedOut;
                break;
            }
            if (waited >= hold_ns) {
                sync_drain(2);
                end = wait_hold::kForced;
                break;
            }
            if (!pause_ns) std::this_thread::yield();
            else wait_hold::gap(pause_ns, since, gate_wait::pause);
        }
        hold_stats.done(end, looks, locks, since());
        if (end == wait_hold::kMet) return 1;
    }
    VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    wi.semaphoreCount = 1;
    wi.pSemaphores = &timeline;
    wi.pValues = &f;
    queue_flush_for(FR_WAIT, timeout_ns);   // ((Triforce) RX_VK_RECORDER_PARTS: the parts waited for within the wait's time)
    const VkResult res = vkWaitSemaphores(dev.device, &wi, timeout_ns);
    static int logged;
    if (res != VK_SUCCESS && timeout_ns > 1000000000ull && logged++ < 8)
        logf("vk: wait for fence %llu (done %llu, pushed %llu): %d", (unsigned long long)f,
             (unsigned long long)completed(), (unsigned long long)pushed.load(), (int)res);
    if (res == VK_ERROR_DEVICE_LOST) device_lost();
    return res == VK_SUCCESS;
}
/// (Triforce) The game's fence waits, timed for the stall line (stall_watch.h); a fence already done is no wait
int wait_counted(uint64_t f, uint64_t timeout_ns) {
    // (Triforce, RX_VK_OCC_QUERY: a wait that ends lets the game read what the GPU finished: the counts of the recordings
    // done are written first. occ_pending is 0 with the switch off)
    if (completed() >= f) {
        if (occ_pending.load(std::memory_order_relaxed)) occ_harvest_done(occ::Stats::kAtWait);
        return 1;
    }
    const auto t0 = std::chrono::steady_clock::now();
    const int ok = wait(f, timeout_ns);
    if (ok && occ_pending.load(std::memory_order_relaxed)) occ_harvest_done(occ::Stats::kAtWait);
    stall_ct.game_wait_ns.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(),
                                    std::memory_order_relaxed);
    stall_ct.game_waits.fetch_add(1, std::memory_order_relaxed);
    return ok;
}
void wait_queue_empty();
bool replay_behind();
void finish() {
    wait_queue_empty();
    wait_value(pushed.load());
}
void wait_writebacks_reading(const void*, uint64_t) {}   // (nothing to write back: the GPU writes guest memory)
/// (host: the CPU is about to read [gpu, gpu + size), nvnMemoryPoolInvalidateMappedRange / nvnBufferInvalidateMappedRange)
/// RX_VK_LOG_INVALIDATE=1: the ranges, 400 lines, and the textures the GPU wrote there (their texels are not in memory)
// ---- live textures' storage, by 4 KB page (as the host made and finalized them, ahead of the replay) ----
// For invalidate: the CPU reads a range back; texels the GPU wrote into a texture there are not in memory until a
// write-back, and a texture the replay has not listed yet (it runs behind) needs it to catch up first. Ranges no live
// texture's storage touches hold buffers only, which the submissions write back themselves: no catch-up for them.
// (Counts per page: storage shared by several textures; two levels, chunks of 1M pages made when first touched.)
constexpr uint64_t kTexPageChunk = 1u << 20;
std::unique_ptr<std::atomic<uint16_t>[]> tex_pages[(1ull << 39 >> 12) / kTexPageChunk];
std::mutex tex_pages_mu;
// (Triforce, 11-14) and by their exact bytes, for the replay thread's readbacks: the page counts above answer "a texture's
// storage is in these pages", and OoT's exposure meter buffers (0x1040 bytes each, read back every frame) share their last
// page with a texture's storage. With the replay a frame behind that answer sent every one of those readbacks to wait for
// the replay thread to have nothing left: the main thread or a worker held for up to a whole replay, 5% of their time at the
// Market, and the frame's hand-over with them. The exact ranges say no texture is there
std::mutex tex_exact_mu;
std::vector<std::pair<uint64_t, uint64_t>> tex_exact;   // (live textures' storage [start, end), the guest window; tex_exact_mu)
void tex_exact_add(uint64_t lo, uint64_t hi, int d) {
    std::lock_guard lk(tex_exact_mu);
    if (d > 0) return tex_exact.emplace_back(lo, hi), void();
    for (size_t i = tex_exact.size(); i-- > 0;)
        if (tex_exact[i].first == lo && tex_exact[i].second == hi) {
            tex_exact[i] = tex_exact.back();
            tex_exact.pop_back();
            return;
        }
}
bool tex_exact_any(uint64_t gpu, uint64_t size) {
    if (gpu >= (1ull << 39)) return true;   // (not tracked: as before)
    std::lock_guard lk(tex_exact_mu);
    for (const auto& r : tex_exact)
        if (r.first < gpu + size && r.second > gpu) return true;
    return false;
}
void tex_pages_add(const nvn_tex* t, int d) {
    if (!t || !t->gpu || t->gpu >= (1ull << 39) || !t->L.size) return;   // (the guest window: virtual pools are not read)
    tex_exact_add(t->gpu, t->gpu + t->L.size, d);
    const uint64_t p0 = t->gpu >> 12, p1 = std::min((t->gpu + t->L.size - 1) >> 12, uint64_t((1ull << 39 >> 12) - 1));
    for (uint64_t p = p0; p <= p1; p++) {
        auto& c = tex_pages[p / kTexPageChunk];
        if (!c) {
            std::lock_guard lk(tex_pages_mu);
            if (!c) {
                auto n = std::make_unique<std::atomic<uint16_t>[]>(kTexPageChunk);
                for (uint64_t i = 0; i < kTexPageChunk; i++) n[i].store(0, std::memory_order_relaxed);
                c = std::move(n);
            }
        }
        std::atomic<uint16_t>& v = c[p % kTexPageChunk];
        if (d > 0) v.fetch_add(1, std::memory_order_relaxed);
        else if (v.load(std::memory_order_relaxed)) v.fetch_sub(1, std::memory_order_relaxed);
    }
}
bool tex_pages_any(uint64_t gpu, uint64_t size) {
    if (gpu >= (1ull << 39)) return true;   // (not tracked: as before)
    const uint64_t p0 = gpu >> 12, p1 = std::min((gpu + size - 1) >> 12, uint64_t((1ull << 39 >> 12) - 1));
    for (uint64_t p = p0; p <= p1; p++) {
        const auto& c = tex_pages[p / kTexPageChunk];
        if (!c) { p = (p / kTexPageChunk + 1) * kTexPageChunk - 1; continue; }
        if (c[p % kTexPageChunk].load(std::memory_order_relaxed)) return true;
    }
    return false;
}
void texture_created_of(const nvn_tex* t) {
    tex_pages_add(t, +1);
    texture_warm_born(t);   // ((Triforce, 11-22, TEX-23) RX_VK_TEX_WARM_LIST: when the game made it, vk_texture.cpp)
}
uint64_t fence();
/// ((Triforce, 11-22, the performance audit's THREAD-25, after Source A's: page_marks.h) 1: invalidate(gpu, size) below would
/// return without waiting for anything, so the host leaves the call out and its thread keeps its virtual core
/// (mkwvk_invalidate_quick; host/rx_backend.c rx_nvn_invalidate). That is: nothing to invalidate; or, below 512 GB, no order
/// ticket of a fast fence poll still to wait for (the wait invalidate() begins with), no live texture's storage in the range
/// (tex_pages_any), no texture the GPU wrote ever listed there and no write-back ever made into its pages. With those,
/// invalidate() does its ticket wait in two loads, finds "never written back", and returns at "no texture's storage there".
/// No lock is taken and nothing waited for. 0: the call is made as before; always 0 unless RX_VK_INVALIDATE_QUICK=1, and
/// with RX_VK_LOG_INVALIDATE, RX_VK_LOG_READBACK or RX_VK_INVALIDATE_WAIT set, which log or wait at every call. Every 10 s
/// a line counts the calls left out and those made. Lab: the knob noinvq makes every call in its phases
int invalidate_quick(uint64_t gpu, uint64_t size) {
    static const bool asked = inv_quick::on(getenv("RX_VK_INVALIDATE_QUICK"), getenv("RX_VK_LOG_INVALIDATE"),
                                                   getenv("RX_VK_LOG_READBACK"), getenv("RX_VK_INVALIDATE_WAIT"));
    if (!asked) return 0;
    inv_quick::Look l;
    l.gpu = gpu, l.size = size;
    bool nothing = false;
    if (!lab_ab::on("noinvq")) {
        if (size && gpu < PageMarks::kSpan && size <= PageMarks::kSpan - gpu) {
            // (the ticket first, as order_ticket_wait reads it: a section that has left has made its marks)
            const uint64_t ticket = fence_poll_fast_on() ? order_ticket.load(std::memory_order_seq_cst) : 0;
            l.ticket_pending = sync_order_mu.left.load(std::memory_order_acquire) < ticket;
            l.tex_storage = tex_pages_any(gpu, size);
            l.vw_marked = texture_gpu_written_marked(gpu, size);
            l.wb_marked = memory_writeback_marked(host->gpu_guest(gpu), size);
        }
        nothing = inv_quick::nothing_to_wait_for(l);
    }
    static std::atomic<int64_t> left_out{0}, made{0}, next_ns{0};
    const int64_t n = (nothing ? left_out : made).fetch_add(1, std::memory_order_relaxed);
    if ((n & 1023) == 0) {   // (a look at the clock every 1024 calls of a kind)
        const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        int64_t at = next_ns.load(std::memory_order_relaxed);
        if (now >= at && next_ns.compare_exchange_strong(at, now + 10000000000LL, std::memory_order_relaxed) && at)
            logf("vk: invalidates: %lld left out with nothing to wait for (the caller kept its virtual core), %lld made "
                 "(RX_VK_INVALIDATE_QUICK=0: all made)", (long long)left_out.exchange(0), (long long)made.exchange(0));
    }
    return nothing ? 1 : 0;
}
// ((Triforce, 11-22, the performance audit's SYNC-19, after Source A's; readback_late.h) RX_VK_READBACK_LATE names ranges the
// CPU reads back without the wait for their write-back, from what guest memory holds: a size in hex, or `newest` (the writer
// is the newest submission handed out). UNSET: NO RULE, every readback waits as before (the audit's lab runs it on a handheld
// first); =0: none either. The lab knob rblate: the camera block's size (3980) in its phases, when the variable is unset
const readback_late::Rules& rb_late_rules() {
    static const readback_late::Rules rules = [] {
        const char* e = getenv("RX_VK_READBACK_LATE");
        const readback_late::Rules r = readback_late::parse(e);
        if (r.any() || r.bad) {
            char sizes[200] = "";
            int o = 0;
            for (int i = 0; i < r.n && o < 180; i++) o += snprintf(sizes + o, sizeof sizes - o, " %#llx", (unsigned long long)r.sizes[i]);
            logf("vk: RX_VK_READBACK_LATE=%s: read back without their write-back's wait: ranges of size%s%s%s; %d parts of the text "
                 "not understood", e, r.n ? sizes : " (none)", r.newest ? ", and ranges whose writer is the newest submission handed out" : "",
                 r.any() ? "" : " (no rule: every readback waits)", r.bad);
        }
        return r;
    }();
    return rules;
}
// ((Triforce, 12-03) RX_VK_READBACK_LATE_SITES (readback_late.h): the call sites read late, the game's InvalidateMappedRange's
// return address (host->nvn_call_lr). Unset: OoT's per-object floats (0x80354174); "0": none
const readback_late::Sites& rb_late_sites() {
    static const readback_late::Sites sites = [] {
        const char* e = getenv("RX_VK_READBACK_LATE_SITES");
        const readback_late::Sites s = readback_late::parse_sites(e);
        char list[200] = "";
        int o = 0;
        for (int i = 0; i < s.n && o < 180; i++) o += snprintf(list + o, sizeof list - o, " %#llx", (unsigned long long)s.lr[i]);
        logf("vk: readbacks read late by their call site (RX_VK_READBACK_LATE_SITES%s%s):%s%s", e ? "=" : "", e ? e : "",
             s.n ? list : " none", s.bad ? " (parts not understood left out)" : "");
        return s;
    }();
    return sites;
}
bool rb_late(uint64_t size, uint64_t writer, uint64_t done, uint64_t handed_out) {
    if (host->nvn_call_lr && readback_late::site_late(rb_late_sites(), host->nvn_call_lr(), writer, done)) return true;
    const readback_late::Rules& r = rb_late_rules();
    if (r.any()) return readback_late::late(r, size, writer, done, handed_out);
    static const bool unset = !getenv("RX_VK_READBACK_LATE") || !*getenv("RX_VK_READBACK_LATE");
    if (!unset || !lab_ab::on("rblate")) return false;
    static const readback_late::Rules lab = readback_late::default_rules();
    return readback_late::late(lab, size, writer, done, handed_out);
}
/// (RX_VK_LOG_READBACK_RANGES=1: the readbacks counted by range, readback_late.h RangeLog; nothing noted without it)
bool rb_ranges_on() {
    static const bool v = getenv("RX_VK_LOG_READBACK_RANGES") && atoi(getenv("RX_VK_LOG_READBACK_RANGES")) != 0;
    return v;
}
std::mutex rb_ranges_mu;
readback_late::RangeLog rb_ranges;   // (rb_ranges_mu)
void rb_ranges_line() {
    std::vector<readback_late::RangeLog::Line> top;
    readback_late::RangeLog::Row other;
    size_t n = 0;
    {
        std::lock_guard lk(rb_ranges_mu);
        top = rb_ranges.top(12), other = rb_ranges.other, n = rb_ranges.rows.size();
    }
    logf("vk: readbacks by range (RX_VK_LOG_READBACK_RANGES; %zu ranges since the start, the 12 that waited longest):", n);
    for (const auto& l : top)
        logf("vk:   %#llx +%#llx: %lld readbacks, %lld waited %.2f ms each (%.1f ms in all), the writer the newest submission at %lld, "
             "read late %lld", (unsigned long long)l.gpu, (unsigned long long)l.size, (long long)l.row.readbacks, (long long)l.row.waits,
             l.row.waits ? l.row.wait_ns / (double)l.row.waits / 1e6 : 0.0, l.row.wait_ns / 1e6, (long long)l.row.newest, (long long)l.row.late);
    if (other.readbacks)
        logf("vk:   past the table's %zu ranges: %lld readbacks, %lld waited %.1f ms in all", n, (long long)other.readbacks,
             (long long)other.waits, other.wait_ns / 1e6);
}
void invalidate(uint64_t gpu, uint64_t size) {
    // RX_VK_READBACK_TICKET: the fast fence poll (wait) no longer waits for the sync_order_mu section in progress (a submit_q /
    // present replay); it notes that section's number t and the CPU's readback here waits until section t has left, before
    // anything else it does. That is all the locked poll gave it: the locked poll took the lock after every section that held
    // it when the poll came, so the readback after it saw every write-back registration those sections made. t is `entered`
    // read at the poll: section t+1 increments it only after taking the lock and before it records anything, so none of its
    // registrations is one the poll was ordered after. Section t's registrations come before its `left` increment (seq_cst);
    // the wait reads left >= t and so sees them all. The ticket is taken before the poll returns, so this thread's next
    // readback sees it, and any thread the game hands work to after the poll sees it or a newer one (which only waits longer).
    // Readbacks with no fast poll before them wait for nothing. The poll's wait (~1.4 ms a frame on the main thread) becomes a
    // wait at the first readback after it, only for what is left of that one section by then
    if (size && fence_poll_fast_on()) order_ticket_wait();
    static const bool log_inv = getenv("RX_VK_LOG_INVALIDATE") != nullptr;
    static std::atomic<int> logged{0};
    if (log_inv && logged++ < 400) {
        std::string hits;
        {
            std::lock_guard lk(replay_mu);
            texture_describe_written(gpu, size, hits);
        }
        logf("vk: invalidate %#llx +%#llx:%s", (unsigned long long)gpu, (unsigned long long)size,
             hits.empty() ? " no texture the GPU wrote" : hits.c_str());
    }
    {   // (EvilBoyce, diagnostics) RX_VK_LOG_READBACK=<present>: from that present on, 300 invalidates with the fence handed
        // out, the GPU's completed value, whether the replay is behind, and the first words the CPU is about to read
        static const int64_t from = getenv("RX_VK_LOG_READBACK") ? atoll(getenv("RX_VK_LOG_READBACK")) : -1;
        static std::atomic<int> n{0};
        if (from >= 0 && presents_now >= from && n++ < 300) {
            uint32_t w[8]{};
            host->gpu_read(gpu, w, sizeof w);
            logf("vk: readback %lld %#llx +%#llx: fence %llu done %llu behind %d | %08x %08x %08x %08x %08x %08x %08x %08x",
                 (long long)presents_now, (unsigned long long)gpu, (unsigned long long)size, (unsigned long long)fence(),
                 (unsigned long long)completed(), (int)replay_behind(), w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7]);
        }
    }
    // (EvilBoyce) GPU results in buffers: the CPU reads them once the submission that writes them back is done. The game
    // reads them when its own pacing says the GPU has finished that frame, which on the console's coherent memory means the
    // values are there; here they reach guest memory only with the write-back at the end of the submission that the replay
    // may not have recorded or the GPU not finished yet. OoT reads its exposure meter (a sum the GPU adds to each frame and
    // the CPU reads and sets to 0) this way: it read 0 one frame, then the old sum came back over the CPU's 0 and the next
    // frame added to it (2x): the exposure stepped 0.2 EV up and down several times a second (the white flashes).
    // RX_VK_NO_READBACK_WAIT=1: as before
    if (size) {
        static const bool off = getenv("RX_VK_NO_READBACK_WAIT") != nullptr;
        bool ever = false;
        uint64_t v0 = 0;   // ((Triforce, 11-22, SYNC-19) the write-back's value as the readback came: the late rule's)
        if (!off && (v0 = memory_writeback_value(host->gpu_guest(gpu), size, &ever), ever)) {
            memory_note_readback(host->gpu_guest(gpu), size);   // (PR 430: the CPU may write it back: memory_rb_refresh)
            static std::atomic<int64_t> calls{0}, waited{0}, ns{0};
            static std::atomic<int64_t> lates{0};   // ((Triforce, 11-22, SYNC-19) read late since the 3000-call line)
            const auto w0 = std::chrono::steady_clock::now();
            bool w = false;
            const uint64_t f0 = fence(), c0 = completed();
            static const bool trace_rb = getenv("RX_VK_LOG_LATE_RANGE") != nullptr;   // ((Triforce, 11-26, diagnostics) the trace's)
            const uint64_t rd0 = trace_rb ? vk_rec_done_now() : 0, rs0 = rec_seq;
            const bool behind0 = replay_behind();
            static const bool no_catchup = getenv("RX_VK_READBACK_NO_CATCHUP") != nullptr;   // (A/B: recorded work only)
            // (hookshot) not on the submitting thread's replay (the default): there what is handed over is recorded at once, and
            // the work not recorded yet is stopped at an event wait. Catching up forced it past that wait, ahead of the work it
            // waits for (OoT's presentation work before the scene's: the fog of the frame before, for a frame, at 1 in 20 of the
            // exposure readbacks). The write-back is waited for on the recordings' timeline instead, which a stopped queue
            // does not hold back
            // (Triforce, 11-14: and on the replay thread with nothing forced, async_unforced: the same rule. The catch-up there
            // held the game's thread for the whole replay behind it, 11.5 ms at 520 of 3000 readbacks at the Market, and made
            // the stopped queues go past their waits)
            const bool unforced = async_unforced() || (!async_on() && sync_waits_on() && !per_queue_fences_off());
            // (Triforce, 11-19, rounds 55 and 56: a wait here on the replay thread, for the jobs handed over before the readback and
            // nothing forced, was tried against the player's character drawn black for a frame after a tour, and taken out again:
            // it cost a quarter of the frame rate (67.7 fps for 85 to 96: the readbacks are the update's workers', about 30 a
            // frame), and RX_VK_LOG_READBACK_ZERO below showed no readback that read 0 at any of 43 such frames)
            // ((Triforce, 11-22, SYNC-19; readback_late.h) a range named by RX_VK_READBACK_LATE whose write-back is still
            // ahead of the GPU: read from what guest memory holds, with neither the catch-up nor the wait below. It keeps its
            // note above. No rule (the default): never late
            const bool is_late = rb_late(size, v0, c0, f0);
            if (is_late) lates.fetch_add(1, std::memory_order_relaxed);
            else if (behind0 && !no_catchup && !unforced) wait_queue_empty(), w = true;   // (work handed over may write it back too)
            // (upstream #2125, behind RX_VK_RB_SETTLE: the stopped work whose waits are met goes on first, never forced: it may
            // be what writes this range, and its write-back is known only once it is recorded)
            // ((Triforce, 11-22, SYNC-29) through the gate with RX_VK_SETTLE_GATE=1 or 2; unset, sync_settle() as it was)
            else if (behind0 && !no_catchup && !async_on() && rb_fix(2)) sync_settle_at(settle_gate::kReadback), w = true;
            const auto w1 = std::chrono::steady_clock::now();
            const uint64_t v = memory_writeback_value(host->gpu_guest(gpu), size, nullptr);
            uint64_t early_seq = 0;   // ((Triforce, 11-26) RX_VK_EARLY_WB: written back at its segment's end: that segment alone)
            if (!is_late && v > completed() && rec_timeline && memory_early_wb_seq(host->gpu_guest(gpu), size, v, &early_seq)) {
                uint64_t rd = 0;
                if (vkGetSemaphoreCounterValue(dev.device, rec_timeline, &rd) != VK_SUCCESS || rd < early_seq) {
                    queue_flush_for(FR_WAIT);
                    VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
                    wi.semaphoreCount = 1, wi.pSemaphores = &rec_timeline, wi.pValues = &early_seq;
                    vkWaitSemaphores(dev.device, &wi, UINT64_MAX);
                    w = true;
                }
            } else if (!is_late && v > completed()) {
                int ok = 0;
                // ((Triforce, 11-27) RX_VK_RB_REC_END, on: the last part of the writer's recording, not its first (readback_recorded_wait)
                if (!(unforced && readback_recorded_wait(v, host->gpu_guest(gpu), size, &ok))) {
                    if (unforced && !async_on() && replay_behind()) wait_queue_empty();   // (not recorded whole: as before)
                    if (async_unforced()) {   // (its recording is being made: when the replay thread has it, on its timeline)
                        while (completed() < v && !readback_recorded_wait(v, host->gpu_guest(gpu), size, &ok) && async_wait_step(v)) {}
                        if (completed() < v && !ok) wait_value(v);
                    } else {
                        // ((Triforce, 11-22, SYNC-122) the fallback: counted; in slices that look the recording up under
                        // RX_VK_WB_WAIT_REC=1 or 2, else wait_value(v) as it was)
                        readback_fallback_wait(v, unforced);
                    }
                }
                w = true;
            }
            {   // ((Triforce, 11-26, diagnostics) RX_VK_LOG_LATE_RANGE: the traced range's readbacks after their wait
                static const uint64_t lo = getenv("RX_VK_LOG_LATE_RANGE") ? strtoull(getenv("RX_VK_LOG_LATE_RANGE"), nullptr, 16) : 0;
                static std::atomic<int> tn{0};
                static const uint64_t from = getenv("RX_VK_LOG_TRACE_FROM") ? strtoull(getenv("RX_VK_LOG_TRACE_FROM"), nullptr, 10) : 0;
                if (lo && gpu >= lo && gpu < lo + 0x1000 && completed() >= from && tn.fetch_add(1) < 600) {
                    uint32_t w0w = 0;
                    host->gpu_read(gpu, &w0w, 4);
                    const int64_t tn = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
                    logf("vk: trace readback %#llx: recordings done %llu of %llu, fence %llu, done %llu before, %llu after, write-back %llu, waited %d (%.3f ms), at %.3f ms | %08x",
                         (unsigned long long)gpu, (unsigned long long)rd0, (unsigned long long)rs0, (unsigned long long)f0, (unsigned long long)c0, (unsigned long long)completed(),
                         (unsigned long long)v, (int)w, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - w0).count(),
                         (tn % 1000000000000ll) / 1e6, w0w);
                }
            }
            if (w) {
                waited++;
                const int64_t d = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - w0).count();
                ns += d;
                static const bool log_each = getenv("RX_VK_LOG_READBACK_WAITS") != nullptr;
                static std::atomic<int> logged{0};
                if (log_each && presents_now > 4000 && logged++ < 300)
                    logf("vk: readback wait %lld %#llx +%#llx: %.2f ms (catch-up %.2f) value %llu, fence %llu, done %llu, behind %d",
                         (long long)presents_now, (unsigned long long)gpu, (unsigned long long)size, d / 1e6,
                         std::chrono::duration_cast<std::chrono::nanoseconds>(w1 - w0).count() / 1e6, (unsigned long long)v,
                         (unsigned long long)f0, (unsigned long long)c0, (int)behind0);
            }
            if (rb_ranges_on()) {   // ((Triforce, 11-22, SYNC-19) by range: which ones wait, how long, and whose writer is the newest)
                const int64_t d = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - w0).count();
                std::lock_guard rk(rb_ranges_mu);
                rb_ranges.note(gpu, size, w, d, v0 >= f0, is_late);
            }
            {   // ((Triforce, a diagnostic) RX_VK_LOG_READBACK_ZERO=1: a range whose first words are all 0 as the game is about to
                // read them, where they were not at its readback before: which readback hands the game a word it set to 0
                // itself, the frame, and how far the replay was. 6000 lines a run at most
                static const bool zlog = getenv("RX_VK_LOG_READBACK_ZERO") != nullptr;
                if (zlog) {
                    static std::mutex zm;
                    static std::unordered_map<uint64_t, uint8_t> last;   // (a range: 1 not all 0 at its last readback, 2 all 0)
                    static int zn;
                    uint32_t zw[8]{};
                    host->gpu_read(gpu, zw, (size_t)std::min<uint64_t>(size, sizeof zw));
                    bool nz = false;
                    for (const uint32_t x : zw) nz |= x != 0;
                    std::lock_guard zk(zm);
                    uint8_t& l = last[gpu];
                    if (l == 1 && !nz && zn++ < 6000)   // ((Triforce, 11-27) with the writer's recording's parts: readback_zero_line)
                        readback_zero_line((long long)presents_now, gpu, size, f0, v, (int)behind0, (int)w);
                    l = nz ? 1 : 2;
                }
            }
            if (++calls % 3000 == 0) {
                const int64_t n = waited.exchange(0);
                logf("vk: readbacks of GPU results: %lld of 3000 waited for their write-back, %.2f ms each", (long long)n,
                     n ? ns.exchange(0) / (double)n / 1e6 : 0.0);
                // ((Triforce, 11-22, SYNC-19) those read late, and the ranges' table)
                if (const int64_t late_n = lates.exchange(0))
                    logf("vk: readbacks of GPU results: %lld of 3000 read late, without their write-back's wait (RX_VK_READBACK_LATE)",
                         (long long)late_n);
                if (rb_ranges_on()) rb_ranges_line();
                // ((Triforce, 11-22, SYNC-29) the readback's looks at the stopped queues (RX_VK_RB_SETTLE), and those the gate skipped
                {
                    const int64_t looks = st_settle_looks[settle_gate::kReadback].exchange(0), skips = st_settle_skips[settle_gate::kReadback].exchange(0);
                    if (looks || skips)
                        logf("vk: readbacks of GPU results: %lld looked at the stopped queues first (RX_VK_RB_SETTLE), %lld skipped the "
                             "look (RX_VK_SETTLE_GATE: no CPU signal since the last look)", (long long)looks, (long long)skips);
                }
                // ((Triforce, 11-22, SYNC-122) those whose write-back was not recorded yet: the submissions' timeline's wait)
                if (const int64_t fb = st_rb_fb.exchange(0)) {
                    const int64_t fb_ns = st_rb_fb_ns.exchange(0), held = st_rb_fb_held.exchange(0),
                                  held_ns = st_rb_fb_held_ns.exchange(0), at_rec = st_rb_fb_at_rec.exchange(0);
                    logf("vk: readbacks of GPU results: %lld of them waited on the submissions' timeline, their write-back not "
                         "recorded yet, %.2f ms each; %lld ended at their writer's recording (RX_VK_WB_WAIT_REC=1); %lld went on "
                         "%.2f ms in all after it was done (counted with RX_VK_WB_WAIT_REC=2: what 1 would not have waited)",
                         (long long)fb, fb_ns / (double)fb / 1e6, (long long)at_rec, (long long)held, held_ns / 1e6);
                }
                readback_went_on_line();   // ((Triforce, 11-27) those whose writer's recording went on past a part)
            }
        }
    }
    // (textures the GPU wrote there: their texels into memory before the CPU reads it, as vmap_changing does. The game
    // waited for the work that wrote them; the replay is caught up first)
    {   // (RX_VK_READBACK_OFF_FILE=<path> (A/B): while that file exists, not)
        static const char* off_file = getenv("RX_VK_READBACK_OFF_FILE");
        if (off_file && GetFileAttributesA(off_file) != INVALID_FILE_ATTRIBUTES) return;
    }
    // (the replay caught up first only for ranges a texture the GPU wrote may be in: MKW invalidates a few buffer
    // ranges every frame (GPU results it reads back, written back with their submission; one of them a ring of
    // slots at a new address each time), and the catch-up for each held its main thread until the replay had
    // recorded everything queued: ~10% of the main thread's time. A 1 MB region caught up for kProbe times without a
    // texture found holds buffers only from then on; one a texture was ever found in keeps the catch-up.
    // RX_VK_INVALIDATE_WAIT=1: every range, as before)
    // (decided by the live textures' storage, not by what the replay has listed: a region guessed to hold buffers
    // only, after probes that found no texture, left MKW's Grand Prix waiting at its map for a texture's texels)
    static const bool always = getenv("RX_VK_INVALIDATE_WAIT") != nullptr;
    // ((Triforce, 11-26) RX_VK_INVALIDATE_WAIT_SIZES=<hex,hex,...>: the catch-up below for buffer ranges of those sizes too, as
    // RX_VK_INVALIDATE_WAIT gives every range; RX_VK_LOG_INVALIDATE_SIZES=1: the sizes of the buffer ranges that would have caught
    // up, counted and logged every 3000)
    static const std::vector<uint64_t> wait_sizes = [] {
        std::vector<uint64_t> v;
        if (const char* e = getenv("RX_VK_INVALIDATE_WAIT_SIZES"))
            for (const char* q = e; *q;) {
                char* end = nullptr;
                const uint64_t x = strtoull(q, &end, 16);
                if (end == q) break;
                v.push_back(x);
                q = *end == ',' ? end + 1 : end;
            }
        return v;
    }();
    static const bool log_sizes = getenv("RX_VK_LOG_INVALIDATE_SIZES") != nullptr;
    if (!size) return;
    // (hookshot) and on the submitting thread's replay, the catch-up lets on what may go without forcing anything past its wait
    // (once the exposure readback above no longer did, this one forced OoT's presentation work on, every frame or two)
    const bool unforced = !async_on() && sync_waits_on() && !per_queue_fences_off();
    if (!texture_gpu_written_in(gpu, size)) {
        if (!replay_behind()) return;
        const bool sized = !wait_sizes.empty() && std::find(wait_sizes.begin(), wait_sizes.end(), size) != wait_sizes.end();
        if (log_sizes && !tex_pages_any(gpu, size)) {
            static std::mutex sm;
            static std::map<uint64_t, int64_t> by;
            static int64_t n;
            std::lock_guard lk(sm);
            by[size]++;
            if (++n % 3000 == 0) {
                std::string line;
                for (const auto& [sz, k] : by) line += " " + std::to_string(k) + "x" + std::to_string(sz);
                logf("vk: invalidates of buffer ranges with the replay behind, by size (3000):%s", line.c_str());
                by.clear();
            }
        }
        if (!always && !sized && !tex_pages_any(gpu, size)) return;   // (no texture's storage there: buffers only)
        // (Triforce: RX_VK_TEX_EXACT=1, the lab: none in these bytes, no wait: see tex_exact. NOT the default: the wait is the
        // one that orders the exposure meter. Without it the Market flickered at once, 4,416 cell blinks in 6,732 frames against
        // 0, for 70.3 fps against 67.6-68.0: the game reads each frame's sums whole, after that frame's replay and GPU work)
        if (static const bool exact = getenv("RX_VK_TEX_EXACT") != nullptr; exact && !always && async_unforced() && !tex_exact_any(gpu, size)) return;
        unforced ? sync_settle_at(settle_gate::kTexture) : wait_queue_empty();   // ((Triforce, 11-22, SYNC-29) gated at level 2 only)
        if (!texture_gpu_written_in(gpu, size)) return;
    }
    {   // (what the catch-ups for a texture cost the game's thread, every 300 calls)
        static std::atomic<int64_t> calls{0}, ns{0};
        const auto w0 = std::chrono::steady_clock::now();
        unforced ? sync_settle_at(settle_gate::kTexture) : wait_queue_empty();   // ((Triforce, 11-22, SYNC-29) gated at level 2 only)
        ns += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - w0).count();
        if (++calls % 300 == 0) {
            logf("vk: invalidate %#llx +%#llx: textures there; the catch-ups waited %.2f ms each (300 calls)",
                 (unsigned long long)gpu, (unsigned long long)size, ns.exchange(0) / 300.0 / 1e6);
            // ((Triforce, 11-22, SYNC-29) the texture sites' looks at the stopped queues, and those the gate skipped
            const int64_t looks = st_settle_looks[settle_gate::kTexture].exchange(0), skips = st_settle_skips[settle_gate::kTexture].exchange(0);
            if (looks || skips)
                logf("vk: invalidate: the texture catch-ups looked at the stopped queues %lld times, %lld looks skipped "
                     "(RX_VK_SETTLE_GATE=2: no CPU signal since the last look)", (long long)looks, (long long)skips);
        }
    }
    std::lock_guard lk(replay_mu);
    texture_flush_to_guest(gpu, size);
}
void do_texture_released(const nvn_tex* t) {
    std::lock_guard lk(replay_mu);
    if (t) {
        mkwvk::texture_released(t->serial);   // (vk_bank.cpp: the registrations of it)
        mkwvk::texture_released(t);           // (vk_texture.cpp: its image may take CPU writes again)
    }
}

// ---- presents ----
struct Frame {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence done = VK_NULL_HANDLE;
    VkSemaphore acquired = VK_NULL_HANDLE;
};
Frame frames[3];
uint32_t frame_index = 0;
int64_t presents = 0;

// offscreen (no window): the picture, and the readback of a screenshot
VkImage off_image = VK_NULL_HANDLE;
VmaAllocation off_alloc = nullptr;
// (two readbacks, by the present's parity: a shot is read at a later present, after that one's own copy was submitted,
// and with one buffer the CPU read it while the GPU wrote the next frame over it: torn shots, and flashes counted)
VkBuffer shot_bufs[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
VmaAllocation shot_allocs[2] = {nullptr, nullptr};
void* shot_maps[2] = {nullptr, nullptr};
// (RX_VK_SHOT_W / RX_VK_SHOT_H: another size, e.g. the game's output size for its own pixels)
uint32_t shot_dimension(const char* text, uint32_t fallback) {
    if (!text) return fallback;
    if (!*text) return 0;
    uint32_t value = 0;
    for (; *text; text++) {
        if (*text < '0' || *text > '9') return 0;
        const uint32_t digit = (uint32_t)(*text - '0');
        if (value > (UINT32_MAX - digit) / 10) return 0;
        value = value * 10 + digit;
    }
    return value;
}
const uint32_t kShotW = shot_dimension(getenv("RX_VK_SHOT_W"), 1280),
               kShotH = shot_dimension(getenv("RX_VK_SHOT_H"), 720);
VkImage shot_image = VK_NULL_HANDLE;
VkImageView shot_view = VK_NULL_HANDLE;   // (hookshot: RX_VK_SHOT_MENU's menu draws through it)
VkBuffer made_buf = VK_NULL_HANDLE;   // (RX_VK_SHOT_MADE: a made frame's readback)
VmaAllocation made_buf_alloc = nullptr;
void* made_map = nullptr;
VkImage made_image = VK_NULL_HANDLE;
VmaAllocation made_image_alloc = nullptr;
VmaAllocation shot_image_alloc = nullptr;

bool shot_dimensions_ready() {
    static int state = 0;
    if (state) return state > 0;
    state = -1;
    const uint32_t limit = dev.props.limits.maxImageDimension2D;
    const uint64_t pixels = (uint64_t)kShotW * kShotH, row = (uint64_t)kShotW * 3 + 1;
    bool valid = false;
    if (kShotW && kShotH && kShotW <= limit && kShotH <= limit && pixels <= SIZE_MAX / 4) {
        const uint64_t raw = row * kShotH;
        // write_png emits one IDAT: zlib header, stored blocks (5 bytes per65535), and Adler32.
        // PNG chunks are limited to2^31-1 bytes. This is an encoder limit, not a memory budget.
        constexpr uint64_t max_chunk = 0x7fffffffu;
        if (raw <= max_chunk) {
            const uint64_t encoded = 2 + raw + 5 * ((raw + 65534) / 65535) + 4;
            valid = encoded <= max_chunk && encoded <= SIZE_MAX - 4;
        }
    }
    if (!valid) {
        logf("vk: screenshots disabled: RX_VK_SHOT_W/H must be positive decimal dimensions within the device limit "
             "(%u) and the PNG/readback size limits (got %ux%u)", limit, kShotW, kShotH);
        return false;
    }
    state = 1;
    return true;
}

bool made_shot_init() {
    if (made_image) return true;
    VkImage next_image = VK_NULL_HANDLE;
    VmaAllocation next_alloc = nullptr, next_buf_alloc = nullptr;
    VkBuffer next_buf = VK_NULL_HANDLE;
    void* next_map = nullptr;
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ci.extent = {kShotW, kShotH, 1};
    ci.mipLevels = ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (!create_image(ci, next_image, next_alloc)) return false;
    if (!create_buffer((uint64_t)kShotW * kShotH * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true,
                       next_buf, next_buf_alloc, &next_map)) {
        destroy_image(next_image, next_alloc);
        return false;
    }
    made_image = next_image, made_image_alloc = next_alloc;
    made_buf = next_buf, made_buf_alloc = next_buf_alloc, made_map = next_map;
    return true;
}

bool offscreen_init() {
    if (!shot_dimensions_ready()) return false;
    if (off_image) return true;
    VkImage next_off = VK_NULL_HANDLE, next_shot = VK_NULL_HANDLE;
    VkImageView next_view = VK_NULL_HANDLE;
    VmaAllocation next_off_alloc = nullptr, next_shot_alloc = nullptr, next_allocs[2]{};
    VkBuffer next_bufs[2]{};
    void* next_maps[2]{};
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ci.extent = {dev.swap_extent.width, dev.swap_extent.height, 1};
    ci.mipLevels = ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    bool ok = create_image(ci, next_off, next_off_alloc);
    ci.extent = {kShotW, kShotH, 1};
    ci.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;   // (hookshot: RX_VK_SHOT_MENU draws the menu over it, vk_menu.cpp)
    ok = ok && create_image(ci, next_shot, next_shot_alloc);
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = next_shot;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = ci.format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    ok = ok && vkCreateImageView(dev.device, &vi, nullptr, &next_view) == VK_SUCCESS;
    for (int i = 0; i < 2; i++)
        ok = ok && create_buffer((uint64_t)kShotW * kShotH * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true,
                                 next_bufs[i], next_allocs[i], &next_maps[i]);
    if (!ok) {
        for (int i = 0; i < 2; i++)
            if (next_bufs[i]) destroy_buffer(next_bufs[i], next_allocs[i]);
        if (next_view) vkDestroyImageView(dev.device, next_view, nullptr);
        if (next_shot) destroy_image(next_shot, next_shot_alloc);
        if (next_off) destroy_image(next_off, next_off_alloc);
        return false;
    }
    // Publish the ready marker only after both images, the menu view and both mapped readbacks exist.
    off_image = next_off, off_alloc = next_off_alloc;
    shot_image = next_shot, shot_image_alloc = next_shot_alloc;
    shot_view = next_view;
    for (int i = 0; i < 2; i++)
        shot_bufs[i] = next_bufs[i], shot_allocs[i] = next_allocs[i], shot_maps[i] = next_maps[i];
    return true;
}

void image_barrier(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo d{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    d.imageMemoryBarrierCount = 1;
    d.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &d);
}

// A completed capture copy must also be made available in the host memory domain.
void capture_host_read_barrier(VkCommandBuffer cmd, VkBuffer buffer, VkDeviceSize bytes) {
    VkBufferMemoryBarrier2 b{};
    b.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
    b.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    b.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    b.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.buffer = buffer;
    b.size = bytes;
    VkDependencyInfo d{};
    d.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    d.bufferMemoryBarrierCount = 1;
    d.pBufferMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &d);
}

/// The crop of src (x, y, w, h; w 0: all of it) scaled into a rectangle of dst.
/// An empty source clears the whole destination image; current callers give that fallback a full-image rectangle.
void blit_crop_to_rect(VkCommandBuffer cmd, VkImage src, uint32_t sw, uint32_t sh, const int crop[4], VkImage dst,
                       VkImageLayout dst_layout, PresentRect rect) {
    const PresentSourceRect source = present_source_rect(sw, sh, crop);
    if (!rect.w || !rect.h) return;
    if (!source.w || !source.h) {
        const VkClearColorValue black{{0.0f, 0.0f, 0.0f, 1.0f}};
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cmd, dst, dst_layout, &black, 1, &range);
        return;
    }
    VkImageBlit b{};
    b.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    b.srcOffsets[0] = {(int)source.x, (int)source.y, 0};
    b.srcOffsets[1] = {(int)(source.x + source.w), (int)(source.y + source.h), 1};
    b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    b.dstOffsets[0] = {(int)rect.x, (int)rect.y, 0};
    b.dstOffsets[1] = {(int)(rect.x + rect.w), (int)(rect.y + rect.h), 1};
    vkCmdBlitImage(cmd, src, VK_IMAGE_LAYOUT_GENERAL, dst, dst_layout, 1, &b, VK_FILTER_LINEAR);
}

/// The crop of src scaled to the whole destination (captures keep their existing dimensions).
void blit_crop(VkCommandBuffer cmd, VkImage src, uint32_t sw, uint32_t sh, const int crop[4], VkImage dst,
               VkImageLayout dst_layout, uint32_t dw, uint32_t dh) {
    blit_crop_to_rect(cmd, src, sw, sh, crop, dst, dst_layout, {0, 0, dw, dh});
}

// ---- PNG (stored deflate blocks: no compression library needed) ----
uint32_t crc32(const uint8_t* p, size_t n, uint32_t c = 0xFFFFFFFFu) {
    static const std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> out{};
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t k = i;
            for (int j = 0; j < 8; j++) k = k & 1 ? 0xEDB88320u ^ (k >> 1) : k >> 1;
            out[i] = k;
        }
        return out;
    }();
    for (size_t i = 0; i < n; i++) c = table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c;
}
} // namespace

/// (Triforce) The timeline value after which the GPU is past every recording made so far, for what they may use and is let go
/// now (vk_draw.cpp sampler_retire). Called while replaying, a parallel replay's workers included: they are joined before the
/// next signal is issued. Not the value being recorded: that one may have been reached already when a stopped queue goes on
/// (finish_recording signals only as far as no older submission is unfinished). The next signal follows, on the queue, every
/// recording made before it, a submission's parts and segments too. 0: no timeline, kept for good
uint64_t vk_retirement_value() {
    return timeline && signaled != UINT64_MAX ? signaled + 1 : 0;
}
/// (Triforce) replay_fatal for the renderer's other files (vk_main.cpp: a C++ exception that came out of the renderer,
/// cxx_escape.h): the FATAL line, the host's log written out, exit code 3
[[noreturn]] void vk_fatal(const char* why) {
    replay_fatal(why);
}

/// (Triforce) The device lost's report (vk_draw.cpp checkpoints_report): the queue's timeline as the GPU left it against the
/// values handed out, recorded whole and signalled, and the replay's ways then (the helper threads, the recorder). Read without
/// replay_mu: the thread that lost the device may hold it
void replay_lost_report() {
    uint64_t reached = 0;
    const VkResult r = timeline ? vkGetSemaphoreCounterValue(dev.device, timeline, &reached) : VK_NOT_READY;
    char at[64];
    if (r == VK_SUCCESS) snprintf(at, sizeof at, "%llu", (unsigned long long)reached);
    else snprintf(at, sizeof at, "not readable (%d)", (int)r);
    logf("vk: device lost: the queue's timeline at %s; values handed out %llu, recorded whole %llu, signalled %llu, pushed %llu; "
         "%llu recordings submitted; %lld presents; helper threads %s (%d), the recorder %d (RX_VK_RECORDER)", at,
         (unsigned long long)q_values.load(), (unsigned long long)done_max, (unsigned long long)signaled,
         (unsigned long long)pushed.load(), (unsigned long long)rec_seq, (long long)presents_now,
         par_auto_on ? "in use" : "not in use", par_threads(), rec::mode());
}

/// A submission or a wait came back VK_ERROR_DEVICE_LOST. Nothing sent from here on runs, and the replay kept going: no
/// submission completed again, so no capture or staging arena was let go, and system memory filled until the window was
/// closed (issue 1275: captures kept 25 -> 6527, staging 256 -> 1408 MB). Now the report once (a thread that sees the loss
/// too waits for it, instead of ending the process before it is written), then the process ends as replay_fatal does
[[noreturn]] void device_lost(const char* why) {
    // (Triforce: with the memory handling on trial on this card: off from the next start. Not for a hang the watch below
    // judged, which the driver never called a lost device)
    if (!why) memory_trial_device_lost();
    static std::once_flag once;
    std::call_once(once, checkpoints_report);
    replay_fatal(why ? why
                     : "the GPU device was lost (VK_ERROR_DEVICE_LOST): the driver stopped or reset the GPU, and nothing sent "
                       "to it runs any more (on Linux, dmesg or journalctl -k around this time names the reset)");
}

/// A GPU hang the driver never reports as a lost device. RTX 4070 Ti, NVIDIA 595.99.02, Linux, Hyrule Castle: the kernel's
/// Xid 109 (CTX SWITCH TIMEOUT) ended the game's GPU context, the timeline stopped 4 short of what was sent, and from then
/// on every wait came back VK_TIMEOUT or never came back, none VK_ERROR_DEVICE_LOST: device_lost() did not run, the game
/// froze, and the log had no report of what the GPU was running. A thread reads the timeline once a second from the first
/// present: a lost device it sees goes to device_lost(), and work sent to the queue (vk_timeline_signal_sent, the stall
/// line's queue top) that makes no progress at all for RX_VK_GPU_HANG_SEC seconds (when set; unset or 0 only logs) is taken as a hang and goes
/// there too. The swapchain's image is waited for on the CPU (RX_VK_ACQUIRE_FENCE), so a covered window does not hold the
/// queue; RX_VK_GPU_HANG_SEC=0 logs the stall and lets the game wait. (The other watch, vk_hangdump.cpp's, looks at the
/// frames shown and never ends the game)
void gpu_hang_watch_start() {
    static std::atomic<bool> started{false};
    if (!timeline || started.exchange(true)) return;
    const char* e = getenv("RX_VK_GPU_HANG_SEC");
    const int limit = e ? std::max(0, atoi(e)) : 0;   // ((Triforce) off unless set: a stall is logged, the game is not ended)
    // (atoi reads a typo as 0, which turns the exit off: the value it settled on is logged)
    if (limit) logf("vk: GPU hang watch: work that finishes nothing for %d s ends the game (RX_VK_GPU_HANG_SEC)", limit);
    else logf("vk: GPU hang watch: a stall is only logged (RX_VK_GPU_HANG_SEC=%s)", e ? e : "unset; a number of seconds ends the game with the GPU report");
    std::thread([limit] {
        SetThreadDescription(GetCurrentThread(), L"mkw_vk gpu hang watch");
        uint64_t last = 0;
        int still = 0;
        for (;;) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
            uint64_t done = 0;
            if (vkGetSemaphoreCounterValue(dev.device, timeline, &done) == VK_ERROR_DEVICE_LOST) device_lost();
            const uint64_t sent = vk_timeline_signal_sent();
            if (done >= sent || done != last) {
                last = done, still = 0;
                continue;
            }
            still++;
            if (still == 10 || still % 30 == 0)
                logf("vk: the GPU has finished nothing for %d s: the timeline at %llu, %llu sent (RX_VK_GPU_HANG_SEC=%d)",
                     still, (unsigned long long)done, (unsigned long long)sent, limit);
            if (limit && still >= limit) {
                static char why[256];
                std::snprintf(why, sizeof why, "the GPU hung: no submission finished in %d s, and the driver never reported the "
                              "device lost (on Linux, dmesg or journalctl -k around this time names the fault, an Xid on NVIDIA)", still);
                logf("vk: GPU hang: the timeline at %llu, %llu sent", (unsigned long long)done, (unsigned long long)sent);
                device_lost(why);
            }
        }
    }).detach();
}

bool write_png(const char* path, const uint8_t* rgba, uint32_t w, uint32_t h) {
    auto failed = [path](const char* phase, unsigned error = 0) {
        static std::atomic<unsigned> reported{0};
        if (reported.fetch_add(1, std::memory_order_relaxed) < 8)
            logf("vk: PNG %s failed (error %u): %s", phase, error, path ? path : "(null)");
        return false;
    };
    if (!path || !*path || !rgba || !w || !h || w > 0x7fffffffu || h > 0x7fffffffu)
        return failed("dimensions/path");
    const uint64_t pixels = (uint64_t)w * h;
    if (pixels > SIZE_MAX / 4) return failed("size");
    const uint64_t raw_size = ((uint64_t)w * 3 + 1) * h;
    constexpr uint64_t max_chunk = 0x7fffffffu;
    if (raw_size > max_chunk || 6 + raw_size + 5 * ((raw_size + 65534) / 65535) > max_chunk)
        return failed("size");
    try {
        std::vector<uint8_t> raw;
        raw.reserve((size_t)(w * 3 + 1) * h);
        for (uint32_t y = 0; y < h; y++) {
            raw.push_back(0);
            for (uint32_t x = 0; x < w; x++) {
                const uint8_t* q = rgba + ((size_t)y * w + x) * 4;
                raw.insert(raw.end(), q, q + 3);
            }
        }
        std::vector<uint8_t> z = {0x78, 0x01};
        uint32_t a = 1, b = 0;
        for (uint8_t c : raw) a = (a + c) % 65521, b = (b + a) % 65521;
        for (size_t at = 0; at < raw.size();) {
            const size_t n = std::min<size_t>(65535, raw.size() - at);
            z.push_back(at + n == raw.size() ? 1 : 0);
            z.push_back((uint8_t)n), z.push_back((uint8_t)(n >> 8));
            z.push_back((uint8_t)~n), z.push_back((uint8_t)(~n >> 8));
            z.insert(z.end(), raw.begin() + (long)at, raw.begin() + (long)(at + n));
            at += n;
        }
        const uint32_t adler = b << 16 | a;
        for (int i = 3; i >= 0; i--) z.push_back((uint8_t)(adler >> (i * 8)));

        // Encode before opening a file; only a completed private temporary replaces the destination.
        // ((Triforce, handoff §8) the pictures are written on threads of their own: the exit waits for one under way, and
        // none begins once it has begun, file_writers.h)
        const file_writers::Writing writing;
        if (!writing) return failed("the game's end");
        static std::atomic<uint64_t> next{0};
        std::string temporary;
        FILE* f = nullptr;
        for (int attempt = 0; attempt < 128; attempt++) {
            temporary = std::string(path) + ".part." + std::to_string(next.fetch_add(1, std::memory_order_relaxed));
            f = fopen(temporary.c_str(), "wbx");
            if (f || errno != EEXIST) break;
        }
        if (!f) return failed("open", errno);
        bool ok = true;
        unsigned error = 0;
        const char* phase = "write";
        auto put = [&](const void* bytes, size_t n) {
            if (ok && n && fwrite(bytes, 1, n, f) != n) {
                error = errno ? errno : EIO;
                ok = false;
            }
        };
        auto be32 = [&](uint32_t v) {
            const uint8_t q[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
            put(q, sizeof q);
        };
        auto chunk = [&](const char* type, const uint8_t* d, size_t n) {
            be32((uint32_t)n);
            put(type, 4);
            put(d, n);
            be32(crc32(d, n, crc32((const uint8_t*)type, 4)) ^ 0xFFFFFFFFu);
        };
        static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
        put(sig, sizeof sig);
        const uint8_t ihdr[13] = {(uint8_t)(w >> 24), (uint8_t)(w >> 16), (uint8_t)(w >> 8), (uint8_t)w,
                                 (uint8_t)(h >> 24), (uint8_t)(h >> 16), (uint8_t)(h >> 8), (uint8_t)h, 8, 2, 0, 0, 0};
        chunk("IHDR", ihdr, sizeof ihdr);
        chunk("IDAT", z.data(), z.size());
        chunk("IEND", nullptr, 0);
        if (fclose(f) != 0) {
            if (ok) phase = "close", error = errno ? errno : EIO;
            ok = false;
        }
        if (ok) {
            phase = "publish";
#ifdef _WIN32
            ok = MoveFileExA(temporary.c_str(), path, MOVEFILE_REPLACE_EXISTING) != 0;
            if (!ok) error = GetLastError();
#else
            ok = rename(temporary.c_str(), path) == 0;
            if (!ok) error = errno;
#endif
        }
        if (!ok) {
            if (remove(temporary.c_str()) != 0) failed("temporary cleanup", errno);
            return failed(phase, error);
        }
        return true;
    } catch (const std::exception&) {
        return failed("encoding allocation");
    }
}

// (Triforce) outside the unnamed namespace below: vk_framegen.cpp reads it too (AMD FSR 4's frame generation is told
// whether the picture is HDR10 codes), as it reads present_kind
std::atomic<bool> present_native_pq{false};   // (do_present: the game's picture is already HDR10)
namespace {
// ---- (Triforce) the control bridge's shots (host/control.c, HOS_CONTROL): a PNG of the first present after a given one,
// asked for from another thread. Read back as RX_VK_SHOTS' are (at a later present, once the GPU reached it, and written on a
// thread of its own), with an image and a buffer of their own: the two kinds never share a readback. Never waited for: a
// present looks at the readback once its value is completed() and moves on otherwise. Without the bridge nothing is asked:
// a present reads one atomic (shot_ask_count) and moves on ----
struct ShotAsk {
    std::string path;
    int64_t after = -1;
    void (*done)(void* ctx, int64_t present, int ok) = nullptr;
    void* ctx = nullptr;
};
std::mutex shot_ask_mu;
std::deque<ShotAsk> shot_asks;          // (shot_ask_mu)
std::atomic<int> shot_ask_count{0};     // (shot_asks' size, read without the lock at each present)
struct { bool on; uint64_t value; int64_t present; ShotAsk ask; } shot_asked{};   // (replay_mu: the one being read back)
VkImage ask_image = VK_NULL_HANDLE;
VmaAllocation ask_image_alloc = nullptr, ask_buf_alloc = nullptr;
VkBuffer ask_buf = VK_NULL_HANDLE;
void* ask_map = nullptr;

int shot_ask(const char* path, int64_t after, void (*done)(void*, int64_t, int), void* ctx) {
    if (!path || !*path || !done) return 0;
    std::lock_guard lk(shot_ask_mu);
    if (shot_asks.size() >= 16) return 0;
    shot_asks.push_back({path, after, done, ctx});
    shot_ask_count.store((int)shot_asks.size(), std::memory_order_release);
    return 1;
}
bool shot_ask_init() {
    if (ask_image) return true;
    if (!shot_dimensions_ready()) return false;   // (RX_VK_SHOT_W/H out of bounds: no shots of either kind)
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation image_alloc = nullptr, buf_alloc = nullptr;
    VkBuffer buf = VK_NULL_HANDLE;
    void* map = nullptr;
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ci.extent = {kShotW, kShotH, 1};
    ci.mipLevels = ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (!create_image(ci, image, image_alloc)) return false;
    if (!create_buffer((uint64_t)kShotW * kShotH * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, buf, buf_alloc, &map)) {
        destroy_image(image, image_alloc);
        return false;
    }
    ask_image = image, ask_image_alloc = image_alloc, ask_buf = buf, ask_buf_alloc = buf_alloc, ask_map = map;
    return true;
}
/// (do_present, replay_mu) the copy of this present for the first shot asked for before it, unless one is being read back
void shot_ask_record(VkCommandBuffer cmd, VkImage src, uint32_t sw, uint32_t sh, const int crop[4], uint64_t value) {
    if (!shot_ask_count.load(std::memory_order_acquire) || shot_asked.on || !src) return;
    ShotAsk a;
    {
        std::lock_guard lk(shot_ask_mu);
        if (shot_asks.empty() || shot_asks.front().after >= presents) return;
        a = std::move(shot_asks.front());
        shot_asks.pop_front();
        shot_ask_count.store((int)shot_asks.size(), std::memory_order_release);
    }
    if (!shot_ask_init()) {
        a.done(a.ctx, presents, 0);
        return;
    }
    image_barrier(cmd, ask_image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    blit_crop(cmd, src, sw, sh, crop, ask_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kShotW, kShotH);
    image_barrier(cmd, ask_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    const VkBufferImageCopy c{0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {kShotW, kShotH, 1}};
    vkCmdCopyImageToBuffer(cmd, ask_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, ask_buf, 1, &c);
    capture_host_read_barrier(cmd, ask_buf, (VkDeviceSize)kShotW * kShotH * 4);
    shot_asked.on = true, shot_asked.value = value, shot_asked.present = presents, shot_asked.ask = std::move(a);
}
/// (do_present, replay_mu) the shot being read back, once the GPU is past it: never waited for
void shot_ask_take() {
    if (!shot_asked.on || completed() < shot_asked.value) return;
    invalidate_mapped(ask_buf_alloc, (uint64_t)kShotW * kShotH * 4);   // (non-coherent host memory: what the GPU wrote)
    auto px = std::make_shared<std::vector<uint8_t>>((const uint8_t*)ask_map, (const uint8_t*)ask_map + (size_t)kShotW * kShotH * 4);
    ShotAsk a = std::move(shot_asked.ask);
    const int64_t at = shot_asked.present;
    shot_asked.on = false;
    std::thread([px, a, at] {
        // (through a file of its own and a rename: whoever is told the path never reads half a picture)
        const std::string part = a.path + ".part";
        bool ok = write_png(part.c_str(), px->data(), kShotW, kShotH);
        if (ok) {
            std::remove(a.path.c_str());
            ok = std::rename(part.c_str(), a.path.c_str()) == 0;
        }
        if (!ok) std::remove(part.c_str());
        logf("vk: present %lld %s %s (the control bridge)", (long long)at, ok ? "written to" : "could not be written to",
             a.path.c_str());
        a.done(a.ctx, at, ok ? 1 : 0);
    }).detach();
}
void frame_info(int64_t* replayed, int64_t* draws, int* width, int* height) {
    int64_t v[4] = {0, 0, 0, 0};
    draw_stats(&v[0], &v[1], &v[2], &v[3]);   // (counters the replay's thread writes: read as they are, a sample)
    if (replayed) *replayed = __atomic_load_n(&presents_now, __ATOMIC_RELAXED);
    if (draws) *draws = v[0];
    if (width) *width = (int)dev.swap_extent.width;
    if (height) *height = (int)dev.swap_extent.height;
}

int64_t fps_n = 0;
std::chrono::steady_clock::time_point fps_t = std::chrono::steady_clock::now();

/// RX_VK_SLOW_LOG=<ms>: a frame that long after the last: its replay's times, for what the stutters are
void log_slow_frame() {
    static const int limit = getenv("RX_VK_SLOW_LOG") ? atoi(getenv("RX_VK_SLOW_LOG")) : 0;
    if (!limit) return;
    static auto last_t = std::chrono::steady_clock::now();
    static int64_t last[PROF_COUNT];
    static int64_t last_pl, last_tr, last_d, last_up;
    static int logged;
    const auto now = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(now - last_t).count();
    last_t = now;
    int64_t d = 0, sk = 0, di = 0, pl = 0, tr = 0, fl = 0, up = 0, astc = 0, upb = 0;
    draw_stats(&d, &sk, &di, &pl);
    shader_stats(&tr, &fl);
    texture_stats(&up, &astc, &upb);
    if (ms >= limit && d - last_d >= 500 && logged < 800) {
        logged++;
        const auto dp = [](int i) { return (prof_ns[i] - last[i]) / 1e6; };
        logf("vk: slow frame at present %lld: %.1f ms; submit %.1f, draw %.1f, descriptors %.1f, pipelines %.1f, programs %.1f, "
             "commands %.1f, memory sync %.1f, queue submit %.1f, slot wait %.1f; %lld draws, %lld new pipelines, %lld new programs, "
             "%lld uploads", (long long)presents, ms, dp(PROF_SUBMIT), dp(PROF_DRAW), dp(PROF_DESC), dp(PROF_PIPE), dp(PROF_PROGRAM),
             dp(PROF_CMDS), dp(PROF_MEMSYNC), dp(PROF_QSUBMIT), dp(PROF_SLOTWAIT), (long long)(d - last_d), (long long)(pl - last_pl),
             (long long)(tr - last_tr), (long long)(up - last_up));
    }
    for (int i = 0; i < PROF_COUNT; i++) last[i] = prof_ns[i];
    last_pl = pl, last_tr = tr, last_d = d, last_up = up;
}

uint64_t made_ring[32];
int64_t made_ring_present = 0;
/// (Triforce) The parallel replay over the frames since the last line: in how many of them the helper threads recorded, the
/// command buffers in segments and on the replay thread alone (and why), and the time: the dry pass's, the replay thread's
/// wait for the segments, and their recording on all threads (the replay time line's draw, commands and descriptors count
/// the helper threads' time too, summed). Nothing while there are no helper threads
void par_stats_line(int frames, int used) {
    if (par_threads_max() < 2 || frames <= 0) return;
    static int64_t l[13];
    const int64_t v[13] = {par_st.segmented, par_st.alone_off, par_st.alone_debug, par_st.alone_order, par_st.alone_small,
                           par_st.segments, par_st.tails, par_st.work, par_st.tail_work, par_st.rec_ns, par_st.tail_wait_ns,
                           par_st.wait_ns, par_st.dry_ns};
    int64_t d[13];
    for (int i = 0; i < 13; i++) d[i] = v[i] - l[i], l[i] = v[i];
    const double f = frames;
    logf("vk: a frame's parallel replay: helper threads recorded in %d of %d frames (%s); command buffers a frame: %.1f in "
         "segments (%.1f segments, %.1f of them a tail recorded in order from the upscale on, %.0f%% of the draws and "
         "dispatches there), %.1f on the replay thread alone (%.1f off or the trials' serial way, %.1f small, %.1f DLSS or FSR "
         "kept in order, %.1f dumps or profiles); dry pass %.2f ms, the replay thread was %.2f ms in the segments' part (its waits "
         "for them, their submits, and those it recorded itself: the next line), which took %.2f ms on all threads (the tail "
         "waited %.2f ms for those before it)",
         used, frames, par_auto() ? (par_auto_on ? "the trials keep them" : "the trials keep the replay thread alone") : "always",
         d[0] / f, d[5] / f, d[6] / f, d[7] ? 100.0 * (double)d[8] / (double)d[7] : 0.0, (d[1] + d[2] + d[3] + d[4]) / f,
         d[1] / f, d[4] / f, d[3] / f, d[2] / f, d[12] / f / 1e6, d[11] / f / 1e6, d[9] / f / 1e6, d[10] / f / 1e6);
    // (Triforce, 11-15) its parts (ParStats), and the segments' GPU time (gpu_time_collect), while the threads recorded any
    static int64_t lp[11], l_gpu_seg;
    const int64_t pv[11] = {par_st.setup_ns, par_st.first_ns, par_st.wake_ns, par_st.wakes, par_st.longest_ns, par_st.submit_ns,
                            par_st.post_ns, par_st.own_ns, par_st.own, par_lock_wait_ns.load(), par_locks.load()};
    int64_t p[11];
    for (int i = 0; i < 11; i++) p[i] = pv[i] - lp[i], lp[i] = pv[i];
    const int64_t gpu_seg = st_gpu_seg_ns - l_gpu_seg;
    l_gpu_seg = st_gpu_seg_ns;
    if (!d[0]) return;
    const double cbs = (double)d[0];
    // (the replay thread's wait: its time in the segments' part less its own recording and the submits)
    const double waited = (double)(d[11] - p[7] - p[5]);
    logf("vk: a frame's parallel replay, its parts (ms a frame unless said): setup %.2f (the part before submitted, the segments' "
         "recordings begun), the first segment to the GPU %.2f ms after its command buffer's replay began (each one's), the helper "
         "threads began a segment %.3f ms after they were given it (each), recording %.2f on all threads (%.2f of it by the replay "
         "thread, %.1f segments), each command buffer's longest segment %.2f ms (its mean %.2f), the replay thread waited %.2f, "
         "submits %.2f, the recording after them %.2f; the recording lock waited for %.3f (taken %.0f times); GPU time in "
         "segments %.2f",
         p[0] / f / 1e6, p[1] / cbs / 1e6, p[3] ? p[2] / (double)p[3] / 1e6 : 0.0, d[9] / f / 1e6, p[7] / f / 1e6, p[8] / f,
         p[4] / cbs / 1e6, d[5] ? d[9] / (double)d[5] / 1e6 : 0.0, waited / f / 1e6, p[5] / f / 1e6, p[6] / f / 1e6,
         p[9] / f / 1e6, p[10] / f, gpu_seg / f / 1e6);
    // ((Triforce, the third performance audit's P6) the spins before those waits: helper_spin.h, par_worker_main, replay_handle)
    static int64_t ls[6];
    const int64_t sv[6] = {par_pool.spun.load(), par_pool.slept.load(), par_pool.spin_ns.load(), par_st.seg_spun.load(),
                           par_st.seg_slept.load(), par_st.seg_spin_ns.load()};
    int64_t s[6];
    for (int i = 0; i < 6; i++) s[i] = sv[i] - ls[i], ls[i] = sv[i];
    logf("vk: a frame's parallel replay, its spins (RX_VK_HELPER_SPIN_US=%lld; 0: off): the helper threads found a segment in "
         "the spin %.1f times, went to sleep for one %.1f times, spun %.3f ms (all threads); the replay thread's waits for a "
         "segment ended in the spin %.1f times, slept %.1f times, spun %.3f ms",
         (long long)(helper_spin::spin_ns() / 1000), s[0] / f, s[1] / f, s[2] / f / 1e6, s[3] / f, s[4] / f, s[5] / f / 1e6);
}

/// (Triforce, 11-15) RX_VK_RECORDER=thread: a frame's share of the recorder thread's work (the driver's calls it made for the
/// replay thread, which the replay time line's commands no longer has: it has their packing), and of the replay thread's waits
/// for it, beside the commands left on the replay thread. The way to read what it saves: commands with it against without it
void rec_stats_line(int frames) {
    if (rec::mode() != rec::THREAD || frames <= 0) return;
    const rec::Recorder& g = rec::g_rec;
    static uint64_t l[4];
    const uint64_t v[4] = {g.all_packets.load(), g.all_busy_ns.load(), g.all_waits.load(), g.all_wait_ns.load()};
    double d[4];
    for (int i = 0; i < 4; i++) d[i] = (double)(v[i] - l[i]) / frames, l[i] = v[i];
    logf("vk: a frame's recorder thread (RX_VK_RECORDER=thread): %.0f of the replay's calls made by it in %.2f ms; the replay thread "
         "waited for it %.1f times, %.2f ms (the replay time line's commands are its packing now; a parallel replay's segments make "
         "their calls themselves)", d[0], d[1] / 1e6, d[2], d[3] / 1e6);
}

void present_thread_line();     // ((Triforce) the present thread's figures, RX_VK_PRESENT_THREAD: below present_image)
int64_t present_waited_ns();    // ((Triforce) present_image's waits for the present before it, counted from the start)

void log_frame_stats() {
    log_slow_frame();
    memory_ram_watch((uint64_t)presents);   // ((Triforce) the PC's RAM, and every 600 presents the memory line: vk_memory.cpp)
    pipelines_release_tick((uint64_t)presents);   // ((Triforce) with the RAM short, kept pipelines no draw has had: vk_draw.cpp)
    made_ring[presents % 32] = texture_made();
    made_ring_present = presents;
    if (presents % 600 == 0) programs_census_log("play");   // ((Triforce) RX_VK_LOG_PROGRAM_LIFE or RX_VK_LOAD=create: vk_programs.h)
    static int par_used_frames = 0;   // (Triforce: frames whose command buffers the helper threads recorded some of)
    if (par_st.used.exchange(false, std::memory_order_relaxed)) par_used_frames++;
    if (++fps_n == 120) {
        par_stats_line(120, par_used_frames);
        rec_stats_line(120);
        par_used_frames = 0;
        const auto now = std::chrono::steady_clock::now();
        const double secs = std::chrono::duration<double>(now - fps_t).count();
        int64_t d = 0, sk = 0, di = 0, pl = 0, tr = 0, fl = 0, passes = 0, mesh = 0, up = 0, astc = 0, upb = 0;
        int64_t st_clears = 0, masked = 0;
        clear_stats(&st_clears, &masked);
        double pms = 0;
        draw_stats(&d, &sk, &di, &pl);
        draw_stats2(&passes, &mesh, &pms);
        shader_stats(&tr, &fl);
        texture_stats(&up, &astc, &upb);
        int64_t pskip = 0, pwaits = 0;
        double pwait_ms = 0;
        draw_stats3(&pskip, &pwaits, &pwait_ms);
        programs_frames_note();   // ((Triforce) RX_VK_LOAD=create: the load default's safety net, vk_programs.h)
        static int64_t l_pskip, l_pwaits;
        static double l_pwait_ms;
        static int64_t l_reused, l_saves;
        int64_t links = 0, lib_hits = 0, lib_cold = 0, lib_built = 0;
        double link_ms = 0, lib_build_ms = 0;
        static int64_t l_links;
        static double l_link_ms;
        char libs[256] = "";   // (the stage libraries' part of the line, with RX_VK_GPL only: other logs keep the line they had)
        if (draw_stats4(&links, &link_ms, &lib_hits, &lib_cold, &lib_built, &lib_build_ms))
            snprintf(libs, sizeof libs, "; %.2f library links tried (%.2f ms), %lld libraries the driver had and %lld cold in all; "
                     "%lld of the cold built by workers (%.0f ms)", (links - l_links) / 120.0, (link_ms - l_link_ms) / 120.0,
                     (long long)lib_hits, (long long)lib_cold, (long long)lib_built, lib_build_ms);
        // ((Triforce, 11-26, the GPU audit's C02; pickwide.h, vk_shader.cpp program_for_wide) and the graphics draws' programs: by
        // the wide memo, by one pass over their answers, by program_for; with RX_VK_PICK_WIDE=check what the two ways differed in.
        // "by program_for" near the memo's count: more programs in a stretch of the frame than the memo holds, or one program object
        // drawn with three or more sets of vertex inputs or colour types in turn, each noted and replaced. With RX_VK_PICK_WIDE=0
        // and in the lab's nopickwide phases nothing is counted: the picks are 0 there but for what a thread held from before)
        int64_t pw[kProgramWideStats];
        static int64_t l_pw[kProgramWideStats];
        program_wide_stats(pw);
        char pw_check[320] = "";
        if (pw[6] || pw[7])
            snprintf(pw_check, sizeof pw_check, "; RX_VK_PICK_WIDE=check (every draw is program_for's, the memo's picks above were "
                     "compared with it): %lld picks compared, %lld differences (%lld of them a program NOT of the bound textures' types) "
                     "in all", (long long)pw[6], (long long)pw[7], (long long)pw[8]);
        logf("vk: a frame: %.0f draws kept their neighbour's descriptors (%.0f of them through other slots' registrations); "
             "%.0f program picks by the wide memo (%.0f past a uniform update), %.0f by one pass over their answers (%.0f of them "
             "a noted program's first, %.1f types compared), %.0f by program_for (%lld of its programs not of the textures at "
             "their next draw, in all)%s",
             (draw_desc_reused() - l_reused) / 120.0, (draw_slotgen_saves() - l_saves) / 120.0, (pw[0] - l_pw[0]) / 120.0,
             (pw[1] - l_pw[1]) / 120.0, (pw[2] - l_pw[2]) / 120.0, (pw[9] - l_pw[9]) / 120.0, (pw[4] - l_pw[4]) / 120.0,
             (pw[3] - l_pw[3]) / 120.0, (long long)pw[5], pw_check);
        std::memcpy(l_pw, pw, sizeof l_pw);
        l_reused = draw_desc_reused(), l_saves = draw_slotgen_saves();
        logf("vk: a frame: %.1f draws left out (not ready), %.2f waits for shaders or pipelines (%.1f ms); "
             "translation %.0f ms in all, %d jobs queued%s",
             (pskip - l_pskip) / 120.0, (pwaits - l_pwaits) / 120.0, (pwait_ms - l_pwait_ms) / 120.0,
             shader_translate_ms(), jobs_pending(), libs);
        l_pskip = pskip, l_pwaits = pwaits, l_pwait_ms = pwait_ms, l_links = links, l_link_ms = link_ms;
        {
            static const char* names[PROF_COUNT] = {"submit", "present", "draw", "descriptors", "texture lookups",
                                                    "uploads", "pipelines", "programs", "commands", "dispatch",
                                                    "memory sync", "queue submit", "slot wait"};
            static int64_t last[PROF_COUNT];
            char line[600];
            int n = snprintf(line, sizeof line, "vk: a frame's replay time (ms):");
            for (int i = 0; i < PROF_COUNT; i++) {
                n += snprintf(line + n, sizeof line - n, " %s %.2f%s", names[i], (prof_ns[i] - last[i]) / 120.0 / 1e6,
                              i + 1 < PROF_COUNT ? "," : "");
                last[i] = prof_ns[i];
            }
            logf("%s", line);
        }
        {   // ((Triforce) the submit-time captures (vk_memory.cpp capture_make): their time on the game's threads, outside the replay's
            // submit above, and what the copy helpers took off it (RX_VK_CAPTURE_BEHIND)
            MemoryCaptureStats s;
            memory_capture_stats(&s);
            static MemoryCaptureStats l;
            const double f = 120.0;
            logf("vk: a frame's captures at the game's submits: %.2f ms on the game's threads (%.1f captures: scan %.2f, copies made there "
                 "%.2f; the copies behind made or waited for by the replay %.2f); %.2f MB copied, %.2f MB of it behind the submit (parts: "
                 "%.1f by the helpers, %.1f by the replay's reads, %.1f at the end, %.1f waits; %lld pages unreadable)",
                 (s.ns - l.ns + s.wait_ns - l.wait_ns) / f / 1e6, (s.captures - l.captures) / f, (s.scan_ns - l.scan_ns) / f / 1e6,
                 (s.copy_ns - l.copy_ns) / f / 1e6, (s.wait_ns - l.wait_ns) / f / 1e6, (s.pages - l.pages) * 4096.0 / f / 1048576.0,
                 (s.behind - l.behind) * 4096.0 / f / 1048576.0, (s.parts_helper - l.parts_helper) / f, (s.parts_reader - l.parts_reader) / f,
                 (s.parts_finish - l.parts_finish) / f, (s.waited - l.waited) / f, (long long)(s.failed - l.failed));
            l = s;
        }
        present_thread_line();   // ((Triforce) the present's own: its present thread, what the presenting thread waited for)
        int64_t mirrors = 0, sync_b = 0, sync_c = 0, wb_b = 0;
        uint64_t mirror_mb = 0;
        memory_stats(&mirrors, &mirror_mb, &sync_b, &sync_c, &wb_b);
        static int64_t l_sync_b, l_sync_c, l_wb_b;
        logf("vk: a frame: mirrors %lld (%llu MB): %.2f MB synced in %.1f copies, %.2f MB written back",
             (long long)mirrors, (unsigned long long)mirror_mb, (sync_b - l_sync_b) / 120.0 / 1048576.0,
             (sync_c - l_sync_c) / 120.0, (wb_b - l_wb_b) / 120.0 / 1048576.0);
        l_sync_b = sync_b, l_sync_c = sync_c, l_wb_b = wb_b;
        static int64_t l_d, l_sk, l_di, l_pass, l_sub, l_up, l_upb, l_bar, l_ubu, l_ubo, l_wait;
        logf("vk: %lld presents, %.1f fps; a frame: %.0f draws (%.0f skipped), %.0f dispatches, %.0f passes, %.0f "
             "barriers, %.0f submits, %.1f uploads (%.1f MB), %.0f ub updates (%.0f overlays), GPU-bound wait %.1f ms; "
             "%lld pipelines (%.0f ms), %lld programs (%lld failed), %zu textures (%llu MB)",
             (long long)presents, 120.0 / secs, (d - l_d) / 120.0, (sk - l_sk) / 120.0, (di - l_di) / 120.0,
             (passes - l_pass) / 120.0, (st_barriers - l_bar) / 120.0, (st_submits - l_sub) / 120.0,
             (up - l_up) / 120.0, (upb - l_upb) / 120.0 / 1048576.0, (st_ub_updates - l_ubu) / 120.0,
             (st_ub_overlays - l_ubo) / 120.0, (st_wait_ns - l_wait) / 120.0 / 1e6, (long long)pl, pms,
             (long long)tr, (long long)fl, texture_count(), (unsigned long long)(texture_bytes() >> 20));
        {   // ((Triforce, 11-22, the performance audit's SYNC-27) every thread's time in calls that block on the GPU, by kind:
            // what "GPU-bound wait" above, the recording slots' waits alone, does not count (gpu_wait_kinds.h)
            static ::gpu_wait_kinds::Reader waits;
            int64_t ns[::gpu_wait_kinds::KINDS], n[::gpu_wait_kinds::KINDS];
            const int64_t all = waits.take(ns, n);
            if (::gpu_wait_kinds::on())
                logf("vk: host waits for the GPU: %.2f ms a frame (fences %.2f, timelines %.2f, idle %.2f, queries %.2f; %.1f waits a "
                     "frame; all threads; RX_VK_GPU_WAITS=0: not counted)", all / 120.0 / 1e6, ns[::gpu_wait_kinds::FENCE] / 120.0 / 1e6,
                     ns[::gpu_wait_kinds::TIMELINE] / 120.0 / 1e6, ns[::gpu_wait_kinds::IDLE] / 120.0 / 1e6,
                     ns[::gpu_wait_kinds::QUERY] / 120.0 / 1e6,
                     (n[::gpu_wait_kinds::FENCE] + n[::gpu_wait_kinds::TIMELINE] + n[::gpu_wait_kinds::IDLE] + n[::gpu_wait_kinds::QUERY]) / 120.0);
        }
        draw_skip_report(120.0);
        {   // (hookshot: the full barriers recorded and the ones left out as the second of two in a row, RX_VK_BARRIER_DEDUPE_OFF=1)
            static int64_t l_made, l_left;
            int64_t made = 0, left = 0;
            barrier_stats(&made, &left);
            static int64_t l_relaxed;
            const int64_t relaxed = pass_barriers_relaxed();
            logf("vk: a frame: %.1f full barriers recorded, %.1f left out (nothing recorded since the one before), %.1f pass starts "
                 "ordered in their fragment stages only (the default with NVIDIA's driver; RX_VK_PASS_BARRIER=full: none)", (made - l_made) / 120.0, (left - l_left) / 120.0,
                 (relaxed - l_relaxed) / 120.0);
            l_made = made, l_left = left, l_relaxed = relaxed;
            std::string fl;   // (NVN's barrier bits: ORDER_PRIMITIVES 1, ORDER_FRAGMENTS 2, ORDER_FRAGMENTS_TILED 4, ORDER_INDIRECT_DATA 8, INVALIDATE_TEXTURE 0x10, _SHADER 0x20, _TEXTURE_DESCRIPTOR 0x40, _ZCULL 0x80)
            std::lock_guard lk(st_barrier_flags_mu);
            for (const auto& [bits, n] : st_barrier_flags) {
                char b[48];
                snprintf(b, sizeof b, " %#x: %.1f;", (unsigned)bits, n / 120.0);
                fl += b;
            }
            logf("vk: a frame: the game's barriers by their NVN flags:%s", fl.c_str());
            st_barrier_flags.clear();
        }
        static int64_t l_gpu, l_gpu_up, l_busy, l_up_ring;
        static uint64_t l_made;
        // ((Triforce, 12-03) and how many of the uploads' timestamps came through the ring a frame: each a driver call before)
        char up_ring[64] = "";
        if (ts_ring_map) snprintf(up_ring, sizeof up_ring, "; %.1f of them a frame read from the ring", (st_ring_up_read - l_up_ring) / 120.0);
        l_up_ring = st_ring_up_read;
        logf("vk: GPU time %.1f ms a frame (the longest submission %.1f ms); %.1f textures made a frame; (Triforce) the uploads' command "
             "buffers %.1f ms a frame more (the longest %.1f ms)%s",
             (st_gpu_ns - l_gpu) / 120.0 / 1e6, st_gpu_max_ns / 1e6, (texture_made() - l_made) / 120.0,
             (st_gpu_up_ns - l_gpu_up) / 120.0 / 1e6, st_gpu_up_max_ns / 1e6, up_ring);
        l_gpu_up = st_gpu_up_ns, st_gpu_up_max_ns = 0;
        {   // (issue 109: the movie networks too slow on this card: left out from now on, vk_draw.cpp movie_networks_slow)
            static const bool keep_all = getenv("RX_VK_NETWORK_KEEP") && !strcmp(getenv("RX_VK_NETWORK_KEEP"), "all");
            // ((Triforce, 12-03) the card's busy time, not the intervals' sum: gpu_busy.h frame_ms. The union counts the uploads'
            // command buffers too, as the clock's does)
            const int64_t busy = gpu_busy_ns();
            const double gpu_ms = ::mkwvk::gpu_busy::frame_ms((st_gpu_ns - l_gpu) / 120.0 / 1e6, (busy - l_busy) / 120.0 / 1e6,
                                                              ts_dyn_union(), ts_gpu_limited, ts_ema_span_ns / 1e6);
            const double draws = (d - l_d) / 120.0;
            l_busy = busy;
            if (!keep_all && gpu_ms > 40.0 && draws < 40.0 && !movie_networks_slow.exchange(true))
                logf("vk: %.0f ms of GPU time a frame for %.0f draws (a movie): its upscaler networks are left out from now on "
                     "(a linear upscale; RX_VK_NETWORK_KEEP=all keeps them)", gpu_ms, draws);
            menu_auto_tune(gpu_ms, draws, secs > 0 ? 120.0 / secs : 0.0);   // ((Triforce) Auto (this PC)'s tuning, while it is On
        }
        l_made = texture_made();
        {
            static int64_t l_ub, l_un;
            int64_t ub = 0, un = 0;
            texture_unswizzle_stats(&ub, &un);
            logf("vk: a frame: %.2f MB unswizzled on the CPU in %.2f ms", (ub - l_ub) / 120.0 / 1048576.0,
                 (un - l_un) / 120.0 / 1e6);
            l_ub = ub, l_un = un;
        }
        l_gpu = st_gpu_ns, st_gpu_max_ns = 0;
        gprof_report(120);
        l_d = d, l_sk = sk, l_di = di, l_pass = passes, l_sub = st_submits, l_up = up, l_upb = upb, l_bar = st_barriers;
        l_ubu = st_ub_updates, l_ubo = st_ub_overlays, l_wait = st_wait_ns;
        fps_t = now, fps_n = 0;
    }
}

// ---- (Triforce) The hold of the last picture (present_hold.h, the owner's choice): a frame drawn with a texture still owed
// its first bytes (vk_texture.cpp new_texture_later, the frame's uploads past their budget) is not shown; the window gets the
// last complete picture again, the Insert menu, the counters and the notices drawn over it as over any frame (present_image),
// until a frame is drawn with every texture complete or the hold reaches its bound. The picture is a copy of the window
// texture shown last, taken at the hold's first frame (that texture is not the one the held frame drew into, and nothing has
// drawn into it since: the game draws its frames into its window textures in turn), in an image of its own kept while holds
// come (let go 1800 presents after the last). RX_VK_HOLD_MS=<ms>: the bound (250); 0: no hold and no new texture left for
// later, the frame that takes them all at once as before
int64_t hold_bound_ns() {
    static const int64_t v = (int64_t)((getenv("RX_VK_HOLD_MS") ? atof(getenv("RX_VK_HOLD_MS")) : 250.0) * 1e6);
    return v > 0 ? v : 0;
}
present_hold::State hold;
struct HoldNow { bool held = false; double ms = 0; } hold_now;   // (this present's, for the stall line)
double hold_stretch_longest = 0;   // (the longest hold that ended since the last 600-frame line, ms)
std::atomic<bool> held_last{false};   // (the last present held its frame: present_held_last)
std::atomic<bool> held_now{false};    // (the present under way shows the held picture: present_hold_now)
std::atomic<bool> after_hold_now{false};   // (the present under way is the first shown after a hold: present_after_hold)
thread_local bool smooth_mine = false;     // ((Triforce) the present under way is one of the game's, from do_present: smooth_present)
/// The window texture shown last, for the held picture's copy: the texture (while texture_gone says it is there still), or
/// the present's own copy of it in the presented format (do_present's Retyped ring, which a held frame does not touch)
struct LastShown {
    bool on = false;
    const Texture* tex = nullptr;
    uint32_t id = 0;
    uint64_t gone = 0;
    VkImage copy = VK_NULL_HANDLE;
    VkFormat f = VK_FORMAT_UNDEFINED;
    uint32_t w = 0, h = 0;
    int crop[4] = {0, 0, 0, 0};
    bool has_crop = false, pq = false;
} last_shown;
struct HeldPicture {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation alloc = nullptr;
    VkImageView view = VK_NULL_HANDLE;
    VkFormat f = VK_FORMAT_UNDEFINED;
    uint32_t w = 0, h = 0;
    int crop[4] = {0, 0, 0, 0};
    bool has_crop = false, pq = false;
    bool valid = false;      // (holds the picture of the hold under way)
    int64_t used_at = 0;     // (the present it was last shown at)
} held_pic;
void held_drop() {
    if (held_pic.view) vkDestroyImageView(dev.device, held_pic.view, nullptr);
    if (held_pic.image) destroy_image(held_pic.image, held_pic.alloc);
    held_pic = HeldPicture{};
}
/// At a hold's first frame, in its present's recording: the picture shown last copied into the held image. False when there
/// is none to take (no frame shown yet, the texture gone, or the held frame drew into that same texture): the hold then
/// presents nothing, and the window keeps the picture it was given last, the overlays with it
bool held_take(VkCommandBuffer cmd, const Texture* now) {
    held_pic.valid = false;
    if (!last_shown.on || !last_shown.w || !last_shown.h || last_shown.f == VK_FORMAT_UNDEFINED) return false;
    VkImage from = last_shown.copy;
    if (!from) {
        if (!last_shown.tex || last_shown.tex == now || texture_destroyed_since(last_shown.id, last_shown.gone)) return false;
        from = last_shown.tex->image;
    }
    if (!from) return false;
    if (held_pic.image && (held_pic.f != last_shown.f || held_pic.w != last_shown.w || held_pic.h != last_shown.h)) {
        std::lock_guard qk(dev.present_mu);   // (the old one may still be in a present)
        device_wait_idle_locked();
        held_drop();
    }
    if (!held_pic.image) {
        VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ic.imageType = VK_IMAGE_TYPE_2D, ic.format = last_shown.f, ic.extent = {last_shown.w, last_shown.h, 1};
        ic.mipLevels = 1, ic.arrayLayers = 1, ic.samples = VK_SAMPLE_COUNT_1_BIT, ic.tiling = VK_IMAGE_TILING_OPTIMAL;
        ic.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        if (!create_image(ic, held_pic.image, held_pic.alloc)) {
            held_pic = HeldPicture{};
            static int told;
            if (told++ < 4) logf("vk: hold: no image for the held picture could be made: the window keeps its last one");
            return false;
        }
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = held_pic.image, vi.viewType = VK_IMAGE_VIEW_TYPE_2D, vi.format = last_shown.f;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (vkCreateImageView(dev.device, &vi, nullptr, &held_pic.view) != VK_SUCCESS) held_pic.view = VK_NULL_HANDLE;
        held_pic.f = last_shown.f, held_pic.w = last_shown.w, held_pic.h = last_shown.h;
        image_barrier(cmd, held_pic.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    }
    full_barrier(cmd);
    VkImageCopy c{};
    c.srcSubresource = c.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.extent = {last_shown.w, last_shown.h, 1};
    vkCmdCopyImage(cmd, from, VK_IMAGE_LAYOUT_GENERAL, held_pic.image, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
    full_barrier(cmd);
    std::memcpy(held_pic.crop, last_shown.crop, sizeof held_pic.crop);
    held_pic.has_crop = last_shown.has_crop, held_pic.pq = last_shown.pq;
    held_pic.valid = true;
    return true;
}
/// At the top of each present: this frame held or shown, the mode of the next frame's draws, and a line for each hold that ended
bool hold_step() {
    const int64_t bound = dev.offscreen ? 0 : hold_bound_ns();
    const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const uint64_t present = (uint64_t)presents + 1;   // (this one's number: do_present counts it further down)
    // ((Triforce) and a frame with draws left out because their pipeline was still being made: held the same way (NX2navi's
    // frame hold; vk_draw.cpp, pipe_wait.h). RX_VK_HOLD_PIPELINES=0: those frames are shown, as before)
    const int64_t left_out = draw_left_out_take();
    const bool held = present_hold::decide(hold, bound, texture_frame_owed() > 0 || left_out > 0, now, present);
    hold_now.held = held, hold_now.ms = held ? (now - hold.since_ns) / 1e6 : 0;
    texture_hold_mode(present_hold::mode(hold, bound, present + 1));
    draw_hold_mode(present_hold::mode(hold, bound, present + 1));
    held_last.store(held, std::memory_order_relaxed);
    if (hold.ended_frames) {
        const double ms = hold.ended_ns / 1e6;
        hold_stretch_longest = std::max(hold_stretch_longest, ms);
        static int told;
        if (told++ < 40 || hold.holds % 100 == 0) {
            char rest[160] = "";
            if (hold.ended_bounded)
                snprintf(rest, sizeof rest, "; it reached its bound: the rest were uploaded at once, and no picture is held for the "
                         "next %llu presents", (unsigned long long)(hold.rest_until - present));
            logf("vk: hold: the last picture was held %.0f ms (%lld frames not shown) while new textures or pipelines came in%s (%lld holds so far; "
                 "RX_VK_HOLD_MS=0: none)", ms, (long long)hold.ended_frames, rest, (long long)hold.holds);
        }
    }
    if (!hold.holding && held_pic.image && presents > held_pic.used_at + 1800) held_drop();   // (long done with on the GPU)
    return held;
}

/// (hookshot) Once a game frame: every 600 a status line (the video memory, DLSS's details while it draws), and every 60
/// a look at the driver's allowance, warned of once when the use passes it (again only after it was back under)
void status_tick() {
    namespace sl = status_line;
    static uint64_t frames = 0;
    const int lab_col = lab_ab::phase_tick();   // (lab: this frame's A/B phase, the trace's last column)
    if (lock_census::enabled()) {   // ((Triforce, THREAD-68) lab: with a knob lockcensus the census counts only in that knob's phases)
        static const bool knob = [] {
            bool k = false;
            for (int i = 0; i < lab_ab::n_knobs; i++) k = k || occ::knob_names(lab_ab::knobs[i].name, "lockcensus");
            return k;
        }();
        if (knob) lock_census::phase_on.store(lab_ab::on("lockcensus"), std::memory_order_relaxed);
    }
    if (lab_ab::each_line[0]) logf("%s", lab_ab::each_line), lab_ab::each_line[0] = 0;   // ((Triforce, 11-22, REPLAY-51) an e_ phase's line
    {   // ((Triforce, 11-22, REPLAY-51) the e_ knobs move with the draws between threads unless the helpers' count is pinned)
        static bool told;
        if (!told && lab_ab::n_knobs > 0) {
            told = true;
            if (lab_ab::any_each() && !getenv("RX_VK_PARALLEL"))
                logf("vk: lab A/B: the e_ knobs wait on whichever thread records a draw: pin RX_VK_PARALLEL (0, or a count) for "
                     "phases that compare");
        }
    }
    if (occ_lean_census_on()) {   // ((Triforce, 11-22, DESC-82) RX_VK_OCC_LEAN=3: the occlusion proxies' census, every 600 presents
        static uint64_t presents = 0;
        if (++presents % 600 == 0) {
            char line[1024];
            occ_lean::census.line(line, sizeof line, 600);
            logf("%s", line);
        }
    }
    // (the slowest frame since the last line, present to present: a stall shows here, to be matched with what the log says
    // around it, such as DLSS's feature made again)
    static int64_t last_ns = 0, slowest_ns = 0;
    const int64_t now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (last_ns) slowest_ns = std::max(slowest_ns, now_ns - last_ns);
    // (RX_VK_FRAME_TRACE=1: every frame a line of triforce_frames.csv beside the game, present to present and what the frame did,
    // so that each stutter can be matched to its cause: waits for shaders or pipelines, translation, uploads, the memory sync,
    // pipeline compiles, the GPU behind. RX_VK_FRAME_LOG has the frame times alone)
    // ((Triforce, wp20) and after those columns the frame split as the stall line splits a long one: the replay, the present, what
    // is outside them (the game's own update), and of ours within: frame_trace.h. scripts/frame_rank.py ranks the slow frames by it)
    static FILE* trace = [] {
        if (!getenv("RX_VK_FRAME_TRACE") || !atoi(getenv("RX_VK_FRAME_TRACE"))) return (FILE*)nullptr;
        char exe[MAX_PATH];
        const DWORD n = game_module_path(exe, MAX_PATH);
        std::string dir(exe, n);
        FILE* f = fopen((dir.substr(0, dir.find_last_of("\\/") + 1) + "triforce_frames.csv").c_str(), "w");
        if (f) fprintf(f, "frame,ms,pipe_waits,pipe_wait_ms,left_out,translate_ms,uploads,upload_mb,textures,memsync_ms,pipelines_ms,"
                          "uploads_ms,programs_ms,slot_wait_ms,gpu_behind_ms,draw_ms,desc_ms,cmds_ms,tex_lookup_ms,textures_gone,"
                          "dummies,draws,%s", frame_trace::kColumns);
        if (f) fputs(",lab\n", f);   // ((Triforce, lab) the in-run A/B phase, last: lab_ab.py reads it by name)
        return f;
    }();
    if (trace && last_ns) {
        static int64_t l_ps, l_pw, l_up, l_upb, l_wait, l_prof[PROF_COUNT];
        static double l_pwms, l_tr;
        int64_t ps = 0, pw = 0, up = 0, astc = 0, upb = 0;
        double pwms = 0;
        draw_stats3(&ps, &pw, &pwms);
        texture_stats(&up, &astc, &upb);
        const double tr = shader_translate_ms();
        const auto dp = [](int i) { return (prof_ns[i] - l_prof[i]) / 1e6; };
        static uint64_t l_gone;
        const uint64_t gone = texture_destroy_generation();
        static int64_t l_dummy, l_draws;   // (Triforce: the bindings that sampled the dummy, and the draws, this frame)
        const int64_t dummy = draw_dummy_textures();
        int64_t draws_now = 0, sk_now = 0, di_now = 0, pl_now = 0;
        draw_stats(&draws_now, &sk_now, &di_now, &pl_now);
        // ((Triforce, wp20) the split: this frame's from the counters the stall line reads (frame_trace.h)
        static int64_t l_present_ns, l_game_ns, l_cap_ns, l_wb_ns, l_wb_held_ns, l_qsbg_ns, l_par_wait;
        MemoryCaptureStats caps;
        memory_capture_stats(&caps);
        const int64_t cap_ns = caps.ns + caps.wait_ns;
        const int64_t present_ns = stall_ct.present_ns.load(std::memory_order_relaxed), game_ns = stall_ct.game_wait_ns.load(std::memory_order_relaxed),
                      wb_ns = stall_ct.wb_wait_ns.load(std::memory_order_relaxed), wb_held_ns = stall_ct.wb_held_ns.load(std::memory_order_relaxed),
                      qsbg_ns = stall_ct.qs_bg_ns.load(std::memory_order_relaxed);
        // (the replay thread's wait for the helpers' segments: its time in their part less its own recording and the submits, as
        // the parallel replay line has it)
        const int64_t par_wait = par_st.wait_ns.load() - par_st.own_ns.load() - par_st.submit_ns.load();
        frame_trace::Split sp;
        sp.interval = (now_ns - last_ns) / 1e6, sp.replay = dp(PROF_SUBMIT) + dp(PROF_PRESENT);
        sp.present = (present_ns - l_present_ns) / 1e6;
        sp.dispatch = dp(PROF_DISPATCH), sp.qsubmit = dp(PROF_QSUBMIT);
        sp.par_wait = (par_wait - l_par_wait) / 1e6;
        sp.game_wait = (game_ns - l_game_ns) / 1e6;
        sp.captures = (cap_ns - l_cap_ns) / 1e6;
        sp.wb_wait = (wb_ns - l_wb_ns) / 1e6, sp.wb_held = (wb_held_ns - l_wb_held_ns) / 1e6;
        sp.qs_bg = (qsbg_ns - l_qsbg_ns) / 1e6;
        // ((Triforce, 11-22, SYNC-27) this frame's time in calls that block on the GPU, every thread: the trace's own reader)
        static ::gpu_wait_kinds::Reader trace_waits;
        sp.gpu_waits = trace_waits.take(nullptr, nullptr) / 1e6;
        char split[256];
        frame_trace::line(sp, split, sizeof split);
        char split_lab[288];   // ((Triforce, lab) the in-run A/B phase after the split: the line's last column, 'lab')
        snprintf(split_lab, sizeof split_lab, "%s,%d", split, lab_col);
        l_present_ns = present_ns, l_game_ns = game_ns, l_cap_ns = cap_ns, l_wb_ns = wb_ns, l_wb_held_ns = wb_held_ns;
        l_qsbg_ns = qsbg_ns, l_par_wait = par_wait;
        fprintf(trace, "%llu,%.2f,%lld,%.2f,%lld,%.1f,%lld,%.2f,%zu,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%llu,%lld,%lld,%s\n",
                (unsigned long long)frames, (now_ns - last_ns) / 1e6, (long long)(pw - l_pw), pwms - l_pwms, (long long)(ps - l_ps),
                tr - l_tr, (long long)(up - l_up), (upb - l_upb) / 1048576.0, texture_count(), dp(PROF_MEMSYNC), dp(PROF_PIPE),
                dp(PROF_UPLOAD), dp(PROF_PROGRAM), dp(PROF_SLOTWAIT), (st_wait_ns - l_wait) / 1e6, dp(PROF_DRAW), dp(PROF_DESC),
                dp(PROF_CMDS), dp(PROF_TEXGET), (unsigned long long)(gone - l_gone), (long long)(dummy - l_dummy),
                (long long)(draws_now - l_draws), split_lab);
        l_gone = gone, l_dummy = dummy, l_draws = draws_now;
        if (frames % 60 == 0) fflush(trace);
        l_ps = ps, l_pw = pw, l_pwms = pwms, l_up = up, l_upb = upb, l_tr = tr, l_wait = st_wait_ns;
        std::memcpy(l_prof, prof_ns, sizeof l_prof);
    }
    {   // (Triforce, stall_watch.h) every frame's time into the 600-frame line, present to present and the replay's own (its
        // submits and its present, on whichever threads replay), and a line of where the time of a long one went.
        // RX_VK_STALL_LOG=0: neither; =<ms>: a stall line from that long (default 50)
        namespace sw = stall_watch;
        static const double stall_ms = getenv("RX_VK_STALL_LOG") ? atof(getenv("RX_VK_STALL_LOG")) : sw::kStallMs;
        static sw::Histogram h_present, h_replay;
        static sw::Bound bound;
        static int64_t s_prof[PROF_COUNT], s_part[3], s_wb_ns, s_wb_n, s_wb_bp, s_game_ns, s_game_n, s_present_ns, s_gpu_ns;
        static int64_t s_wb_un, s_wb_un_ns;
        static int64_t s_wb_held, s_wb_held_ns;   // ((Triforce, wp20) the waits that went on after their writer's recording was done)
        static int64_t s_splits, s_lookups, s_pk_lock, s_pk_codes, s_pk_n, s_pk_ns;
        static int64_t s_mk, s_mk_ns, s_mk_later, s_im, s_im_ns, s_rt, s_rt_ns;
        static int64_t s_qsbg, s_qsbg_ns, s_given, s_ahead;
        static int64_t s_present_wait;   // ((Triforce) present_image's waits for the present before, RX_VK_PRESENT_THREAD)
        static int64_t s_ps, s_pw, s_up, s_upb, s_frames, s_lines, s_imp, s_imp_ns, s_pr, s_pr_ns, s_pa, s_later;
        static double s_pwms;
        static int64_t s_new_later, s_new_later_line, s_holds, s_held_frames, s_held_ns, s_bounded;   // ((Triforce) the hold of the last picture)
        if (stall_ms > 0) {
            int64_t ps = 0, pw = 0, up = 0, astc = 0, upb = 0, part[3], imp = 0, imp_ns = 0, pr = 0, pr_ns = 0, pa = 0;
            double pwms = 0;
            draw_stats3(&ps, &pw, &pwms);
            texture_stats(&up, &astc, &upb);
            memory_import_stats(&imp, &imp_ns);
            program_cache_stats(&pr, &pr_ns, &pa);
            int64_t dp_pick = 0, dp_pipe = 0, dp_ready = 0, dp_made = 0, raw_n = 0, raw_ns = 0;   // ((Triforce, test19))
            dispatch_split_stats(&dp_pick, &dp_pipe, &dp_ready, &dp_made);
            readahead_wait_stats(&raw_n, &raw_ns);
            static int64_t s_dp_pick, s_dp_pipe, s_dp_ready, s_dp_made, s_raw_n, s_raw_ns;
            int64_t pf = 0, pah = 0, por = 0, pln = 0, plb = 0;   // ((Triforce, wp18) the pipelines new to the draws, and made ahead)
            pipeline_ahead_stats(&pf, &pah, &por, &pln, &plb);
            static int64_t s_pf, s_pah, s_por, s_pln, s_plb;
            const int64_t later = texture_uploads_later();
            const int64_t new_later = texture_new_later();
            const int64_t splits = texture_split_parts(), lookups = draw_view_lookups();
            int64_t pk_lock = 0, pk_codes = 0, pk_n = 0, pk_ns = 0;
            program_pick_stats(&pk_lock, &pk_codes, &pk_n, &pk_ns);
            int64_t once_n = 0, once_ns = 0, relock_ns = 0;   // ((Triforce) the draws' reads with the shaders' lock let go)
            program_read_stats(&once_n, &once_ns, &relock_ns);
            static int64_t s_once_n, s_once_ns, s_relock_ns;
            int64_t why_un = 0, why_go = 0, why_ahead = 0, by_order = 0;   // ((Triforce) why the draws read what they read; the sessions' order)
            program_order_stats(&why_un, &why_go, &why_ahead, &by_order);
            static int64_t s_why_un, s_why_go, s_why_ahead, s_by_order;
            int64_t mk = 0, mk_ns = 0, mk_later = 0, im = 0, im_ns = 0, rt = 0, rt_ns = 0;
            texture_create_stats(&mk, &mk_ns, &mk_later);
            vma_image_stats(&im, &im_ns, &rt, &rt_ns);
            int64_t given = 0, ahead_n = 0;
            memory_import_churn(&given, &ahead_n);
            const int64_t qsbg = stall_ct.qs_bg.load(std::memory_order_relaxed), qsbg_ns = stall_ct.qs_bg_ns.load(std::memory_order_relaxed);
            for (int i = 0; i < 3; i++) part[i] = memsync_part_ns[i].load(std::memory_order_relaxed);
            const int64_t wb_ns = stall_ct.wb_wait_ns.load(std::memory_order_relaxed), wb_n = stall_ct.wb_waits.load(std::memory_order_relaxed),
                          wb_bp = stall_ct.wb_behind_present.load(std::memory_order_relaxed),
                          wb_un = stall_ct.wb_unsent.load(std::memory_order_relaxed), wb_un_ns = stall_ct.wb_unsent_ns.load(std::memory_order_relaxed),
                          game_ns = stall_ct.game_wait_ns.load(std::memory_order_relaxed), game_n = stall_ct.game_waits.load(std::memory_order_relaxed),
                          present_ns = stall_ct.present_ns.load(std::memory_order_relaxed);
            const int64_t wb_held = stall_ct.wb_held.load(std::memory_order_relaxed), wb_held_ns = stall_ct.wb_held_ns.load(std::memory_order_relaxed);
            static int64_t s_wb_by[::mkwvk::wb_rec_wait::kCallers];   // ((Triforce, 11-22, SYNC-122) the held part by caller)
            int64_t wb_by[::mkwvk::wb_rec_wait::kCallers];
            for (int i = 0; i < ::mkwvk::wb_rec_wait::kCallers; i++) wb_by[i] = stall_ct.wb_held_by_ns[i].load(std::memory_order_relaxed);
            const int64_t present_wait = present_waited_ns();
            MemoryCaptureStats caps;   // ((Triforce) the submit-time captures on the game's threads)
            memory_capture_stats(&caps);
            const int64_t cap_ns = caps.ns + caps.wait_ns;
            static int64_t s_cap_ns;
            const uint64_t ahead = stall_ct.wb_ahead_max.exchange(0, std::memory_order_relaxed);
            if (last_ns) {
                static const char* names[PROF_COUNT] = {"submit", "present", "draw", "descriptors", "texture lookups", "uploads",
                                                        "pipelines", "programs", "commands", "dispatch", "memory sync",
                                                        "queue submit", "slot wait"};
                double d[PROF_COUNT];
                for (int i = 0; i < PROF_COUNT; i++) d[i] = (prof_ns[i] - s_prof[i]) / 1e6;
                sw::Frame f;
                f.no = (int64_t)frames, f.interval = (now_ns - last_ns) / 1e6, f.replay = d[PROF_SUBMIT] + d[PROF_PRESENT];
                h_present.add(f.interval), h_replay.add(f.replay);
                if (f.interval >= stall_ms && bound.take(now_ns)) {
                    f.phases = PROF_COUNT, f.names = names, f.ms = d;
                    f.maps = (part[0] - s_part[0]) / 1e6, f.capture = (part[1] - s_part[1]) / 1e6, f.collect = (part[2] - s_part[2]) / 1e6;
                    f.wb_wait = (wb_ns - s_wb_ns) / 1e6, f.wb_waits = wb_n - s_wb_n, f.wb_ahead = (int64_t)ahead, f.wb_behind_present = wb_bp - s_wb_bp;
                    f.wb_unsent = wb_un - s_wb_un, f.wb_unsent_ms = (wb_un_ns - s_wb_un_ns) / 1e6;
                    f.wb_held = wb_held - s_wb_held, f.wb_held_ms = (wb_held_ns - s_wb_held_ns) / 1e6;
                    for (int i = 0; i < ::mkwvk::wb_rec_wait::kCallers; i++) f.wb_held_by[i] = (wb_by[i] - s_wb_by[i]) / 1e6;
                    f.pipe_waits = pw - s_pw, f.pipe_wait = pwms - s_pwms, f.left_out = ps - s_ps;
                    f.pipes_first = pf - s_pf, f.pipes_ahead = pah - s_pah, f.pipes_order = por - s_por;
                    f.pipes_links = pln - s_pln, f.pipes_libs = plb - s_plb;
                    f.uploads = up - s_up, f.upload_mb = (upb - s_upb) / 1048576.0;
                    f.gpu_bound = (st_wait_ns - s_gpu_ns) / 1e6;
                    f.present = (present_ns - s_present_ns) / 1e6, f.present_wait = (present_wait - s_present_wait) / 1e6;
                    f.game_wait = (game_ns - s_game_ns) / 1e6, f.game_waits = game_n - s_game_n;
                    f.imports = imp - s_imp, f.import_ms = (imp_ns - s_imp_ns) / 1e6;
                    f.prog_reads = pr - s_pr, f.prog_read_ms = (pr_ns - s_pr_ns) / 1e6, f.prog_ahead = pa - s_pa;
                    f.uploads_later = later - s_later;
                    f.new_later = new_later - s_new_later, f.held = hold_now.held, f.hold_ms = hold_now.ms;
                    f.trial_phase = memory_demote_trial(&f.trial_pool);
                    f.split_parts = splits - s_splits, f.view_lookups = lookups - s_lookups;
                    // ((Triforce) the picks' waits to take the lock again after a read with it let go are waits for it too)
                    f.pick_lock_ms = (pk_lock - s_pk_lock + relock_ns - s_relock_ns) / 1e6, f.pick_codes_ms = (pk_codes - s_pk_codes) / 1e6;
                    f.once_waits = once_n - s_once_n, f.once_wait_ms = (once_ns - s_once_ns) / 1e6;
                    f.why_unnamed = why_un - s_why_un, f.why_let_go = why_go - s_why_go, f.why_ahead = why_ahead - s_why_ahead;
                    f.order_taken = by_order - s_by_order;
                    f.pick_inline = pk_n - s_pk_n, f.pick_inline_ms = (pk_ns - s_pk_ns) / 1e6;
                    f.made = mk - s_mk, f.made_ms = (mk_ns - s_mk_ns) / 1e6, f.made_later = mk_later - s_mk_later;
                    f.images = im - s_im, f.images_ms = (im_ns - s_im_ns) / 1e6, f.targets = rt - s_rt, f.targets_ms = (rt_ns - s_rt_ns) / 1e6;
                    f.qs_bg = qsbg - s_qsbg, f.qs_bg_ms = (qsbg_ns - s_qsbg_ns) / 1e6;
                    f.disp_pick_ms = (dp_pick - s_dp_pick) / 1e6, f.disp_pipe_ms = (dp_pipe - s_dp_pipe) / 1e6;
                    f.disp_ready = dp_ready - s_dp_ready, f.disp_made = dp_made - s_dp_made;
                    f.ra_waits = raw_n - s_raw_n, f.ra_wait_ms = (raw_ns - s_raw_ns) / 1e6;
                    f.given_back = given - s_given, f.ahead_sent = ahead_n - s_ahead;
                    f.captures = (cap_ns - s_cap_ns) / 1e6;
                    char line[2048];
                    sw::stall_line(f, line, sizeof line);
                    logf("%s", line);
                    s_lines++;
                }
                if (++s_frames % sw::kEvery == 0) {
                    char a[160], b[160];
                    sw::describe(h_present, a, sizeof a);
                    sw::describe(h_replay, b, sizeof b);
                    const int64_t held = bound.held_since();
                    char c[240] = "";
                    if (hold_bound_ns()) {   // ((Triforce) the holds of the last picture that ended in these frames)
                        sw::Holds hs;
                        hs.holds = hold.holds - s_holds, hs.frames = hold.held_frames - s_held_frames, hs.bounded = hold.bounded - s_bounded;
                        hs.new_later = new_later - s_new_later_line, hs.ms = (hold.held_ns - s_held_ns) / 1e6, hs.longest = hold_stretch_longest;
                        c[0] = ';', c[1] = ' ';
                        sw::describe_holds(hs, hold_bound_ns() / 1e6, c + 2, sizeof c - 2);
                        s_holds = hold.holds, s_held_frames = hold.held_frames, s_bounded = hold.bounded, s_held_ns = hold.held_ns;
                        s_new_later_line = new_later, hold_stretch_longest = 0;
                    }
                    logf("vk: frame times (%d frames): present to present %s; the replay's own %s; %lld stall lines (frames of %.0f ms "
                         "or more), %lld more not logged (at most 3 a second, 1500 a session)%s", sw::kEvery, a, b, (long long)s_lines,
                         stall_ms, (long long)held, c);
                    h_present.reset(), h_replay.reset();
                    s_lines = 0;
                }
            }
            std::memcpy(s_prof, prof_ns, sizeof s_prof);
            std::memcpy(s_part, part, sizeof s_part);
            s_wb_ns = wb_ns, s_wb_n = wb_n, s_wb_bp = wb_bp, s_game_ns = game_ns, s_game_n = game_n, s_present_ns = present_ns;
            s_present_wait = present_wait;
            s_cap_ns = cap_ns;
            s_wb_un = wb_un, s_wb_un_ns = wb_un_ns;
            s_wb_held = wb_held, s_wb_held_ns = wb_held_ns;
            for (int i = 0; i < ::mkwvk::wb_rec_wait::kCallers; i++) s_wb_by[i] = wb_by[i];
            s_gpu_ns = st_wait_ns;
            s_ps = ps, s_pw = pw, s_pwms = pwms, s_up = up, s_upb = upb, s_imp = imp, s_imp_ns = imp_ns;
            s_pr = pr, s_pr_ns = pr_ns, s_pa = pa, s_later = later;
            s_new_later = new_later;
            s_splits = splits, s_lookups = lookups, s_pk_lock = pk_lock, s_pk_codes = pk_codes, s_pk_n = pk_n, s_pk_ns = pk_ns;
            s_mk = mk, s_mk_ns = mk_ns, s_mk_later = mk_later, s_im = im, s_im_ns = im_ns, s_rt = rt, s_rt_ns = rt_ns;
            s_qsbg = qsbg, s_qsbg_ns = qsbg_ns, s_given = given, s_ahead = ahead_n;
            s_dp_pick = dp_pick, s_dp_pipe = dp_pipe, s_dp_ready = dp_ready, s_dp_made = dp_made, s_raw_n = raw_n, s_raw_ns = raw_ns;
            s_pf = pf, s_pah = pah, s_por = por, s_pln = pln, s_plb = plb;
            s_once_n = once_n, s_once_ns = once_ns, s_relock_ns = relock_ns;
            s_why_un = why_un, s_why_go = why_go, s_why_ahead = why_ahead, s_by_order = by_order;
        }
    }
    last_ns = now_ns;
    if (++frames % sl::kCheckEvery) return;
    uint64_t used = 0, allowed = 0;
    const bool known = vram_usage_now(&used, &allowed);
    static bool told_unknown = false;
    if (!known && !told_unknown) {
        told_unknown = true;
        logf("vk: status: the driver gives no video-memory budget (VK_EXT_memory_budget): only the game's own allocations are known");
    }
    char dlss[320] = "";
    const bool line = frames % sl::kEvery == 0;
    const int mode = line ? temporal_status(dlss, sizeof dlss) : temporal_mode();   // (temporal_status: since the last line, so only for one)
    static bool over = false;
    if (known && sl::crossed(over, used, allowed)) {
        char w[200];
        sl::over_text(w, sizeof w, used, allowed, mode);
        logf("%s", w);
    }
    if (!line) return;
    char v[128];
    sl::vram_text(v, sizeof v, used, allowed, known);
    logf("vk: status: %d frames, the slowest %.1f ms; %s%s", sl::kEvery, slowest_ns / 1e6, v, dlss);
    slowest_ns = 0;
}

// (local fix, from the old HDR port) a colour format's bytes a texel, for the present's copy between formats of one size (0: not one of these)
static uint32_t present_texel_bytes(VkFormat f) {
    switch (f) {
    case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SRGB: case VK_FORMAT_B8G8R8A8_UNORM: case VK_FORMAT_B8G8R8A8_SRGB:
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: case VK_FORMAT_A2R10G10B10_UNORM_PACK32: case VK_FORMAT_B10G11R11_UFLOAT_PACK32:
    case VK_FORMAT_E5B9G9R9_UFLOAT_PACK32: case VK_FORMAT_R16G16_SFLOAT: case VK_FORMAT_R16G16_UNORM: case VK_FORMAT_R32_SFLOAT:
        return 4;
    case VK_FORMAT_R16G16B16A16_SFLOAT: case VK_FORMAT_R16G16B16A16_UNORM: case VK_FORMAT_R32G32_SFLOAT:
        return 8;
    case VK_FORMAT_R32G32B32A32_SFLOAT:
        return 16;
    default:
        return 0;
    }
}
uint64_t present_value = 0;   // (the present job's value, handed out as it came; 0: the next one)
// ((Triforce) RX_VK_PRESENT_CHECK: the game frame present_image is called for, do_present's count; 0: not a game frame)
thread_local int64_t present_check_frame = 0;
struct PendingShot {
    bool on = false;
    uint64_t value = 0;
    int64_t presents = 0;
    std::shared_ptr<std::vector<uint8_t>> pixels;
};
std::shared_ptr<std::vector<uint8_t>> shot_pixels(uint64_t at_value, int64_t at_present) {
    wait_value(at_value);
    // The completed transfer may target non-coherent host memory.
    invalidate_mapped(shot_allocs[at_present & 1], (uint64_t)kShotW * kShotH * 4);
    const uint8_t* const sm = (const uint8_t*)shot_maps[at_present & 1];
    return std::make_shared<std::vector<uint8_t>>(sm, sm + (size_t)kShotW * kShotH * 4);
}
/// ((Triforce) NVIDIA DLSS frame generation through Streamline, vk_dlssg.h dlssg::hudless) The present do_present hands to
/// present_image next is a game frame whose picture view can be taken for the picture without the HUD (its picture's own
/// view, not an sRGB one, which would read it decoded): present_image takes it and clears it. The replay thread's own
thread_local bool present_dlssg_picture = false;
void do_present(const nvn_tex* t, const int crop[4]) {
    static PendingShot pending;
    // (hookshot) NVIDIA Reflex (vk_reflex.cpp): this frame's simulation ended, its submission starts; on the way out (after the
    // present) the driver's sleep until the next frame should begin. AMD Anti-Lag 2 (vk_antilag.cpp) waits there as well: the
    // next frame's input stage
    renodx_present();   // (local, RenoDX port) its settings as the menu has them now
    temporal_idle();   // (DLSS, FSR: their video memory let go once not used for a while)
    // ((Triforce) a ReShade preset's: its preparation taken once done, what it no longer uses let go. Nothing with the row Off)
    if (reshade::needs_tick.load(std::memory_order_relaxed)) reshade::tick();
    // (Triforce) the hold of the last picture: whether this frame is shown, before the stall line that says so
    const bool was_held = held_last.load(std::memory_order_relaxed);
    const bool held = hold_step();
    after_hold_now.store(was_held && !held, std::memory_order_relaxed);
    // ((Triforce, 12-08) the Ray tracing rows (vk_rt.h): the frame's notes end and what is unused goes; with every row off a while,
    // the structures and their buffers let go; then the rows as the next frame takes them)
    if (rt::on()) rt::scene_present(), rt::mask_present();
    else rt::scene_idle();
    rt::latch_mode();
    status_tick();   // (the status line, and the video-memory warning)
    reflex_present_begins();
    // (Triforce, NVIDIA DLSS frame generation, vk_dlssg.cpp: Streamline's Reflex sleeps there instead, and the next
    // frame's latency markers start)
    // (Triforce: its time is the present's in the stall line)
    struct ReflexSleep {
        ~ReflexSleep() {
            const auto t0 = std::chrono::steady_clock::now();
            reflex_sleep(); antilag_input(); dlssg::frame_start();
            if (vk_ft_on()) vk_ft("reflex slept %.3f ms", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
            stall_ct.present_ns.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(),
                                          std::memory_order_relaxed);
        }
    } reflex_sleep_after;
    {   // (hookshot, RX_VK_PASS_TRACE_AT=<frames>: the passes of the frames around these frame numbers, for finding what a frame is made of)
        static std::atomic<int64_t> seen{0};
        static const int64_t at = getenv("RX_VK_PASS_TRACE_AT") ? atoll(getenv("RX_VK_PASS_TRACE_AT")) : 0;
        if (at && ++seen % at == 0) pass_traces_log(texture_frame_no() - 1, texture_frame_no());
    }
    static const char* shots = getenv("RX_VK_SHOTS");
    static const int shot_every = getenv("RX_VK_SHOT_EVERY") ? std::max(1, atoi(getenv("RX_VK_SHOT_EVERY"))) : 300;
    VkImage src = VK_NULL_HANDLE;
    VkImageView direct_view = VK_NULL_HANDLE;
    bool dlssg_picture = false;   // ((Triforce) direct_view can be taken for DLSS frame generation's picture without the HUD)
    uint32_t sw = 0, sh = 0;
    bool shot = false, interpolated = false;
    VkImage made_src = VK_NULL_HANDLE;
    const int* show_crop = crop;   // ((Triforce) a held frame's: the held picture's own)
    {
        std::lock_guard lk(replay_mu);
        releases_apply_locked();   // ((Triforce, 11-22, MEM-85) RX_VK_RELEASE_QUEUE's releases, with no queue stopped)
        bench_frame(presents);
        SlowWatch slow("present");
        frame_submits.clear();
        PROF(PROF_PRESENT);
        const uint64_t value = present_value ? present_value : ++q_values;
        present_value = 0;
        rec_value_now = value;
        ub_first_of_recording = ub_updates.size();
        Recording& r = begin_recording(value);
        memory_begin_submission();
        memory_gpu_writes_begin();   // (RX_VK_UB_SNAPSHOT's guard: a submission's start, not a part's: maybe_split, tail_begin)
        Texture* tex = t ? texture_for_present(t) : nullptr;
        static int logged_p;
        if (logged_p++ < 4)
            logf("vk: present texture %#llx %ux%u format %#x: %s", (unsigned long long)(t ? t->gpu : 0),
                 t ? t->d.width : 0, t ? t->d.height : 0, t ? t->d.format : 0,
                 tex ? (tex->gpu_written ? "rendered" : "never rendered") : "no image");
        // ((Triforce) RX_VK_RECORDER_RETIRED=1: every route below names its image in this recording, the blits after
        // texture_frame's sweep: its last value waits for this present and past what the sweep reads as done, so the sweep cannot
        // pool it (its destroys then let go by its ring mark, rec::Retired) or give its memory away ahead of them: a later
        // present's does. Off, or the recorder broken: the sweep reads the GPU at its call, as before)
        const bool retired = rec::retired_on();
        const uint64_t swept_upto = retired ? completed() : 0;   // (the sweep's reading, below)
        if (tex) src = tex->image, sw = tex->width, sh = tex->height;
        if (tex && retired) tex->last_value = std::max(tex->last_value, std::max(value, swept_upto + 1));
        // (Triforce) a held frame shows the held picture (taken at the hold's first frame), or nothing; no frame is made from it
        // by frame generation, and the one shown after a hold starts frame generation's history anew (framegen_new_history)
        if (held) {
            const bool have = hold.frames == 1 ? held_take(r.cmd, tex) : held_pic.valid;
            src = have ? held_pic.image : VK_NULL_HANDLE;
            sw = have ? held_pic.w : 0, sh = have ? held_pic.h : 0;
            if (have) held_pic.used_at = presents;
            if (!dlssg::active() || !have) {   // (its depth and motion are never a made frame's; DLSS frame generation's frame drops them itself)
                fsr3_inputs::Frame dropped;
                fsr3_inputs::take(dropped);
            }
        } else if (was_held && tex) {
            framegen_new_history();
        }
        if (held) show_crop = held_pic.has_crop ? held_pic.crop : nullptr;
        // (local fix, from the old HDR port) the present's own format, when the image found at the window texture's storage was
        // made in another format of the same texel size: HDR turned to Native in play, the game writes RGB10A2 into the window
        // textures that were made as RGBA8. Their bits are copied as they are into an image of the present's format, so a
        // blit reads them as what they are. Each change of the presented format is logged
        const VkFormat want_fmt = t ? vk_format((int)t->d.format).format : VK_FORMAT_UNDEFINED;
        {
            static uint32_t last_fmt = ~0u;
            if (t && (uint32_t)t->d.format != last_fmt) {
                last_fmt = (uint32_t)t->d.format;
                logf("vk: present format %#x (vk %d): the image there is vk %d, %s", (unsigned)t->d.format, (int)want_fmt,
                     tex ? (int)tex->format : -1, tex ? (tex->gpu_written ? "rendered" : "never rendered") : "no image");
            }
        }
        // ((Triforce, FG-5) the retyped copy's view: frame generation copies the frame from it, not from the window texture's
        // own view, which read the game's RGB10A2 bits as RGBA8: wrong colours, not only 8 bits)
        VkImageView retyped_view = VK_NULL_HANDLE;
        if (tex && src && !dev.offscreen && !held) {
            const uint32_t bytes = present_texel_bytes(want_fmt);
            if (want_fmt != VK_FORMAT_UNDEFINED && tex->format != want_fmt && bytes && bytes == present_texel_bytes(tex->format)) {
                struct Retyped { VkImage image = VK_NULL_HANDLE; VmaAllocation alloc = nullptr; VkFormat f = VK_FORMAT_UNDEFINED; uint32_t w = 0, h = 0; VkImageView view = VK_NULL_HANDLE; };
                static Retyped ring[4];   // (frames in flight: the display thread blits one while the next is recorded)
                static unsigned at_ring;
                Retyped& rt = ring[at_ring++ % 4];
                if (rt.f != want_fmt || rt.w != sw || rt.h != sh) {
                    if (rt.image) {
                        {
                            std::lock_guard qk(dev.present_mu);   // (the old one may still be in a blit)
                            device_wait_idle_locked();
                        }
                        if (rt.view) vkDestroyImageView(dev.device, rt.view, nullptr);
                        destroy_image(rt.image, rt.alloc);
                        rt = Retyped{};
                    }
                    VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
                    ic.imageType = VK_IMAGE_TYPE_2D, ic.format = want_fmt, ic.extent = {sw, sh, 1}, ic.mipLevels = 1, ic.arrayLayers = 1;
                    ic.samples = VK_SAMPLE_COUNT_1_BIT, ic.tiling = VK_IMAGE_TILING_OPTIMAL;
                    ic.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
                    if (create_image(ic, rt.image, rt.alloc)) {
                        rt.f = want_fmt, rt.w = sw, rt.h = sh;
                        VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
                        vc.image = rt.image, vc.viewType = VK_IMAGE_VIEW_TYPE_2D, vc.format = want_fmt;
                        vc.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                        if (vkCreateImageView(dev.device, &vc, nullptr, &rt.view) != VK_SUCCESS) rt.view = VK_NULL_HANDLE;
                        image_barrier(r.cmd, rt.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
                        static int told;
                        if (told++ < 4) logf("vk: present: the window texture's image is vk format %d, the present's %d: copied as %d",
                                             (int)tex->format, (int)want_fmt, (int)want_fmt);
                    } else {
                        rt = Retyped{};
                    }
                }
                if (rt.image) {
                    full_barrier(r.cmd);
                    VkImageCopy c{};
                    c.srcSubresource = c.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                    c.extent = {sw, sh, 1};
                    vkCmdCopyImage(r.cmd, src, VK_IMAGE_LAYOUT_GENERAL, rt.image, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
                    full_barrier(r.cmd);
                    src = rt.image;
                    retyped_view = rt.view;
                }
            }
        }
        // (the Insert menu's HDR set to Native: the game, told its display is HDR10, presents PQ codes in RGB10A2 (vk
        // A2B10G10R10); that picture goes to the HDR10 swapchain as it is, not through the SDR-to-HDR pass. Local fix: by the
        // format the game presents, not the cached image's, which stays RGBA8 when HDR is turned on in play)
        const bool native_pq = tex && dev.hdr && opts.hdr == 2 && want_fmt == VK_FORMAT_A2B10G10R10_UNORM_PACK32;
        present_native_pq.store(held ? held_pic.valid && held_pic.pq : native_pq, std::memory_order_relaxed);
        // ((Triforce) NVIDIA DLSS frame generation through Streamline making frames, and given the picture from before the HUD
        // (RX_VK_DLSSG_HUDLESS): the picture's view is made for it too, where the present itself needs none (SDR at the
        // window's size). Not for a held picture, nor HDR Native's (the HUD's passes take the SDR picture alone)
        const bool dlssg_hud = tex && !held && !native_pq && !dev.offscreen && dlssg::active() && dlssg::hudless_wanted() &&
                               dlssg::multiplier() > 1 && !menu_is_open();
        upscale_lod_tick();   // ((Triforce, S8) the texture LOD bias follows DLSS's or FSR's render scale: vk_draw.h)
        n64_tick(present_native_pq.load(std::memory_order_relaxed));   // ((Triforce, N64 Classic, step 8) the TV's switch, once a present)
        if (held) {   // (Triforce: the held picture's own view, for the same passes)
            if (src && !dev.offscreen && (opts.upscale || opts.sharpness || dev.hdr || wide_sides_possible() || colour_vision::enabled(opts.colour_vision)))
                direct_view = held_pic.view;
        } else if (tex && !dev.offscreen && (opts.upscale || opts.sharpness || dev.hdr || wide_sides_possible() ||   // (and ultrawide's menu sides)
                                             colour_vision::enabled(opts.colour_vision) ||   // ((Triforce) and the Colour vision correction)
                                             dlssg_hud)) {   // ((Triforce) and DLSS frame generation's picture without the HUD)
            // Keep the sampled view with the same cached image as the direct present, before advancing its age.
            VkFormat view_format = VK_FORMAT_UNDEFINED;
            direct_view = texture_view(tex, t, nullptr, VK_IMAGE_VIEW_TYPE_2D, ViewUse::Sample, &view_format);
            // ((Triforce, 12-05) HDR turned to Native in play: the passes (scale, sharpness, ultrawide's sides, colour vision)
            // read the retyped copy the blit reads, as frame generation does, not the window texture's own RGBA8 view, which
            // read the game's RGB10A2 bits as RGBA8: wrong colours)
            if (retyped_view) direct_view = retyped_view, view_format = want_fmt;
            tex->last_frame = texture_frame_no();
            tex->last_value = std::max(tex->last_value, value);
            // ((Triforce) the picture without the HUD is copied from this view at the present, as frame generation copies the
            // frame: not from an sRGB view (read decoded, its copy would not be the picture's bytes), nor where the present
            // reads a retyped copy of the window texture (HDR turned to Native in play))
            dlssg_picture = dlssg_hud && direct_view && !retyped_view && view_format != VK_FORMAT_R8G8B8A8_SRGB &&
                            view_format != VK_FORMAT_B8G8R8A8_SRGB && view_format != VK_FORMAT_A8B8G8R8_SRGB_PACK32;
        }
        // (frame interpolation: made frames and this one shown by the display thread, vk_framegen.cpp. Recorded
        // after the submit that signals the present's value, in a submit of its own: the game waits for that value
        // before it submits its next frame, and the interpolation's GPU work (~1 ms) held it back. The display
        // thread's present follows it on the one queue. RX_VK_SHOT_MADE shots need it in this recording.)
        static const bool fg_inline = getenv("RX_VK_SHOT_MADE") != nullptr;
        const bool fg_after = framegen_on() && tex && !fg_inline && !held;
        interpolated = framegen_on() && tex && fg_inline && !held &&
                       framegen_record(r.cmd, retyped_view ? retyped_view : texture_view(tex, t, nullptr, VK_IMAGE_VIEW_TYPE_2D, ViewUse::Sample),
                                       sw, sh, crop);
        texture_frame(retired ? swept_upto : completed());
        last_frame_work.store(frame_work.exchange(0, std::memory_order_relaxed), std::memory_order_relaxed);   // ((Triforce) tex_warm.h)
        full_barrier(r.cmd);
        presents++;
        presents_now = presents;
        ahead_present_note(presents);   // ((Triforce, 12-03) one frame ahead: the presents since a binding read guest memory itself)
        {   // (Triforce, 11-14) this frame's draws, for the predicted pipelines' builder: it rests while the game is in play
            static int64_t d_last;
            int64_t d_now = 0, x;
            draw_stats(&d_now, &x, &x, &x);
            frame_shown_note((int)std::clamp<int64_t>(d_now - d_last, 0, 1 << 30));
            d_last = d_now;
        }
        par_tune_present();   // (Triforce: RX_VK_PARALLEL_AUTO)
        wide_sides_tick();
        if (occ_live) occ_present_tick();   // (Triforce: RX_VK_OCC_QUERY's line every 600 presents)
        framegen_present_tick();   // (Triforce: AMD FSR 4's frame generation context, let go once it is not used: vk_fsr4.h)
        if (presents == 1) hang_watch_start();
        if (presents == 1) gpu_hang_watch_start();   // (and the GPU's: submitted work that stops finishing, reported and ended)
        {   // (EvilBoyce, diagnostics) RX_VK_WATCH_CPU=<present>:<gpu address>[,...] (hex addresses): from that present on, the
            // CPU's writes to those 4 KB pages logged with the writer's stack (host page watch: 12 reports)
            static bool armed = false;
            static const char* e = getenv("RX_VK_WATCH_CPU");
            if (e && !armed && host->watch_guest_writes && presents >= atoll(e)) {
                armed = true;
                for (const char* q = strchr(e, ':'); q && *q;) {
                    char* end;
                    const uint64_t a = strtoull(q + 1, &end, 16);
                    if (end == q + 1) break;
                    if (const uint64_t g = host->gpu_guest(a)) host->watch_guest_writes(g & ~4095ull, 4096);
                    q = *end ? end : nullptr;
                }
            }
        }
        ts_dyn_present();
        ts_anchor_ns = host->ticks() * 32;
        dump_present(presents);
        if (src && (dev.offscreen || shots) && offscreen_init()) {
            if (dev.offscreen) {
                image_barrier(r.cmd, off_image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                blit_crop(r.cmd, src, sw, sh, crop, off_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          dev.swap_extent.width, dev.swap_extent.height);
            }
            // (RX_VK_SHOT_FROM / _TO: every present in that range too)
            static const int64_t shot_from = getenv("RX_VK_SHOT_FROM") ? atoll(getenv("RX_VK_SHOT_FROM")) : -1;
            static const int64_t shot_to = getenv("RX_VK_SHOT_TO") ? atoll(getenv("RX_VK_SHOT_TO")) : -1;
            shot = shots && (presents % shot_every == 0 || (presents >= shot_from && presents <= shot_to));
            // (RX_VK_SHOT_GO=<file>: every present while that file is there too, a test's run of frames)
            static const char* shot_go = getenv("RX_VK_SHOT_GO");
            if (shots && shot_go && !shot) {
                struct stat sb;
                shot = stat(shot_go, &sb) == 0;
            }
            // (RX_VK_SHOT_MENU=1, a debug aid: without a window the Insert menu is neither ticked nor drawn; this ticks it
            // at each present and draws it into the shots, for pictures of it from a headless run)
            static const bool shot_menu = getenv("RX_VK_SHOT_MENU") != nullptr;
            if (shot_menu && dev.offscreen) menu_tick();
            // (RX_VK_SHOT_MADE=1: the frame interpolation made before it too, written beside it as vk_N_made.png)
            static const bool shot_made = getenv("RX_VK_SHOT_MADE") != nullptr;
            uint32_t mw = 0, mh = 0;
            made_src = shot && shot_made && interpolated ? framegen_made_image(&mw, &mh) : VK_NULL_HANDLE;
            if (made_src && !made_shot_init()) made_src = VK_NULL_HANDLE;
            if (made_src) {
                image_barrier(r.cmd, made_image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                blit_crop(r.cmd, made_src, mw, mh, nullptr, made_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kShotW, kShotH);
                image_barrier(r.cmd, made_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                const VkBufferImageCopy c{0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {kShotW, kShotH, 1}};
                vkCmdCopyImageToBuffer(r.cmd, made_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, made_buf, 1, &c);
                capture_host_read_barrier(r.cmd, made_buf, (VkDeviceSize)kShotW * kShotH * 4);
            }
            if (shot) {
                // A pending shot may be two (or more) presents old. Own its pixels before this slot is written again.
                if (pending.on && (pending.presents & 1) == (presents & 1) && !pending.pixels)
                    pending.pixels = shot_pixels(pending.value, pending.presents);
                image_barrier(r.cmd, shot_image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                // (RX_VK_SHOT_FX=1: through the window's scale pass too, ultrawide's menu sides as the window shows them. For headless
                // runs: in a window it resizes the pass's image to the shot's size and the present back again, two device waits a
                // shot, and it is not under present_image_mu, which frame generation's display thread takes for the same pass)
                static const bool shot_fx = getenv("RX_VK_SHOT_FX") != nullptr;
                const VkImage fx_img = shot_fx && tex ? framegen_scale(r.cmd, texture_view(tex, t, nullptr, VK_IMAGE_VIEW_TYPE_2D, ViewUse::Sample),
                                                                       src, sw, sh, crop, kShotW, kShotH) : VK_NULL_HANDLE;
                if (fx_img) full_barrier(r.cmd), blit_crop(r.cmd, fx_img, kShotW, kShotH, nullptr, shot_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kShotW, kShotH);
                else blit_crop(r.cmd, src, sw, sh, crop, shot_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kShotW, kShotH);
                if (shot_menu && dev.offscreen) menu_record_image(r.cmd, shot_image, shot_view, kShotW, kShotH);   // (headless: the menu over the shot)
                image_barrier(r.cmd, shot_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                const VkBufferImageCopy c{0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {kShotW, kShotH, 1}};
                vkCmdCopyImageToBuffer(r.cmd, shot_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, shot_bufs[presents & 1], 1, &c);
                capture_host_read_barrier(r.cmd, shot_bufs[presents & 1], (VkDeviceSize)kShotW * kShotH * 4);
            }
        }
        shot_ask_record(r.cmd, src, sw, sh, crop, value);   // ((Triforce) the control bridge's, host/control.c: none without it)
        texture_end_recording(r.cmd), memory_end_submission(r.cmd);
        full_barrier(r.cmd);
        // (Triforce-dev) a present that leaves work stopped (drain_stale) signals the timeline only as far as no older
        // submission is unfinished, as finish_recording does: signalled up to its own value, the host freed the stopped
        // submissions' command copies (nvn_native.c free_dead_copies) and their replay went on in freed memory
        done_max = std::max(done_max, value);
        {
            const uint64_t oldest = oldest_unfinished();
            const uint64_t at = oldest == UINT64_MAX ? done_max : std::min(done_max, oldest - 1);
            const bool signal = at > signaled;
            if (signal) signaled = at;
            submit_recording(r, signal, at);
        }
        shot_ask_take();   // ((Triforce) the control bridge's: an earlier present's, when the GPU is past it)
        if (pushed.load() < value) pushed = value;
        if (fg_after) {
            // (its slot is free again once the next submit's value is reached: that one comes after it)
            Recording& g = begin_recording(value + 1);
            interpolated = framegen_record(g.cmd, retyped_view ? retyped_view : texture_view(tex, t, nullptr, VK_IMAGE_VIEW_TYPE_2D, ViewUse::Sample),
                                           sw, sh, crop);
            submit_recording(g, false);
        }
        if (interpolated) framegen_queue(value);
        // (the FPS counter's, as frame generation's thread counts what it shows. (Triforce, 11-16: the owner saw no frame
        // generation rate) DLSS frame generation's frames go out inside this present, through Streamline: the frames it shows
        // for it, its multiplier, are what the screen gets; 1 while it does not generate)
        else if (!held) menu_note_frame(true, dlssg::multiplier());
        framegen_idle(interpolated);   // ((Triforce, 11-21, PRESENT-18) after the queue: off for 120 presents, its images go)
        // (Triforce: a held frame is not counted, nothing new is shown; the window texture of a frame shown is noted for the
        // held picture of a hold that may follow)
        if (!held && tex && src && !dev.offscreen) {
            last_shown.on = true;
            last_shown.tex = tex, last_shown.id = tex->id, last_shown.gone = texture_destroyed_count();
            last_shown.copy = src != tex->image ? src : VK_NULL_HANDLE;
            last_shown.f = src != tex->image ? want_fmt : tex->format;   // (the copy's: of the same format as its source)
            last_shown.w = sw, last_shown.h = sh;
            last_shown.has_crop = crop != nullptr;
            if (crop) std::memcpy(last_shown.crop, crop, sizeof last_shown.crop);
            last_shown.pq = native_pq;
        }
        {   // (RX_VK_WAIT_GPU=<frames>: the replay no further ahead of the GPU than that)
            static uint64_t values[8];
            static const int ahead = [] {
                const char* e = getenv("RX_VK_WAIT_GPU");
                const long count = e ? std::strtol(e, nullptr, 10) : 0;
                constexpr long capacity = sizeof(values) / sizeof(values[0]);
                if (count > capacity) logf("vk: RX_VK_WAIT_GPU=%ld exceeds the ring capacity; using %ld", count, capacity);
                return (int)std::clamp<long>(count, 0, capacity);
            }();
            if (ahead > 0) {
                const uint64_t old = values[presents % ahead];
                values[presents % ahead] = value;
                if (old) wait_value(old);
            }
        }
        if (presents % 300 == 0) pipeline_cache_save(false);
        gpl_retire_run();   // ((Triforce) the fast links whole builds replaced, given back once old enough: vk_draw.cpp)
        {   // (RX_VK_DUMP_KEY: F9 dumps the next frame, 8 times at most)
            static const bool dump_key = getenv("RX_VK_DUMP_KEY") != nullptr;
            static bool was_down;
            static int key_left = 8;
            const bool down = dump_key && (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
            if (down && !was_down && key_left > 0) {
                key_left--;
                static const int n = getenv("RX_VK_DUMP_KEY_N") ? std::max(1, atoi(getenv("RX_VK_DUMP_KEY_N"))) : 1;
                logf("vk: F9 at present %lld: the next %d frame(s) are dumped", (long long)presents, n);
                dump_request(presents + 1, n);
            }
            was_down = down;
        }
        {   // (RX_VK_DUMP_FILE=<path>: that file appearing dumps the next frame, and is deleted: a test that steers the
            // game live (HOS_INPUT_LIVE) dumps where it stands)
            // (RX_VK_DUMP_MOD=<m>,<r>[,<n>]: the file arms the next n frames (default 2) whose present is r mod m
            // instead: a glitch that comes back every m frames, dumped in its own frame (the flash detector names it))
            static const char* dump_file = getenv("RX_VK_DUMP_FILE");
            static int mod_m = -1, mod_r = 0, mod_n = 2, mod_left = 0;
            if (mod_m < 0) {
                mod_m = 0;
                if (const char* e = getenv("RX_VK_DUMP_MOD")) sscanf(e, "%d,%d,%d", &mod_m, &mod_r, &mod_n);
            }
            if (dump_file && presents % 10 == 0 && GetFileAttributesA(dump_file) != INVALID_FILE_ATTRIBUTES) {
                DeleteFileA(dump_file);
                if (mod_m > 0) {
                    mod_left = std::max(1, mod_n);
                    logf("vk: dump file at present %lld: the next %d frames at %d mod %d are dumped", (long long)presents,
                         mod_left, mod_r, mod_m);
                } else {
                    logf("vk: dump file at present %lld: the next frame is dumped", (long long)presents);
                    dump_request(presents + 1, 1);
                }
            }
            if (mod_left > 0 && (presents + 2) % mod_m == mod_r) {   // (armed at the present before the frame's own)
                mod_left--;
                dump_request(presents + 1, 1);
            }
        }
        // (a shot is read once the GPU reached its frame, at a later present, and written on a thread of its own:
        // waiting for the GPU and encoding the PNG there took the replay ~570 ms a shot, and frequent shots
        // halved the frame rate test runs measured. RX_VK_SHOT_MADE shots are taken at once, as before.)
        auto take = [&](uint64_t at_value, int64_t at_present) {
            auto px = pending.on && pending.presents == at_present && pending.pixels
                          ? std::move(pending.pixels) : shot_pixels(at_value, at_present);
            // (RX_VK_DUMP_BLACK=<n>: a shot with 12-90% pure black pixels in a lit picture, or a green cast over it,
            // dumps the next frame, n times at most: the glitches some scenes show now and then)
            static int black_left = getenv("RX_VK_DUMP_BLACK") ? atoi(getenv("RX_VK_DUMP_BLACK")) : 0;
            if (black_left > 0) {
                const uint8_t* q0 = px->data();
                uint64_t black = 0, white = 0, sum = 0, ch[3] = {};
                const uint64_t n = (uint64_t)kShotW * kShotH;
                for (uint64_t i = 0; i < n; i++) {
                    const uint8_t* q = q0 + i * 4;
                    black += q[0] < 3 && q[1] < 3 && q[2] < 3;
                    white += q[0] > 235 && q[1] > 235 && q[2] > 235;
                    sum += q[0] + q[1] + q[2];
                    ch[0] += q[0], ch[1] += q[1], ch[2] += q[2];
                }
                // (hookshot: a picture blown out to white, the HUD on it: written as white_<present>.png, 40 of them)
                static int white_left = 40;
                if (at_present > 600 && white * 100 > n * 40 && white_left > 0) {
                    white_left--;
                    logf("vk: present %lld: %.1f%% white pixels, mean %llu %llu %llu", (long long)at_present, 100.0 * white / n,
                         (unsigned long long)(ch[0] / n), (unsigned long long)(ch[1] / n), (unsigned long long)(ch[2] / n));
                    auto w0 = px;
                    const std::string name = std::string(shots) + "/white_" + std::to_string(at_present) + ".png";
                    std::thread([w0, name] { write_png(name.c_str(), w0->data(), kShotW, kShotH); }).detach();
                }
                const bool green = ch[1] * 10 > ch[0] * 12 && ch[1] * 10 > ch[2] * 14 && ch[1] / n > 120;
                if (at_present > 600 && ((black * 8 > n && black * 100 < n * 97 && sum / (n * 3) > 4) || green)) {
                    black_left--;
                    logf("vk: present %lld: %.1f%% black pixels, mean %llu %llu %llu: the next frame is dumped",
                         (long long)at_present, 100.0 * black / n, (unsigned long long)(ch[0] / n),
                         (unsigned long long)(ch[1] / n), (unsigned long long)(ch[2] / n));
                    dump_request(presents + 1);
                }
            }
            // (RX_VK_FLASH=1, with RX_VK_SHOT_EVERY=1: a frame that differs from both its neighbours in a part of the
            // picture where they agree is a one-frame flash: the three are written as flash_<present>_{a,b,c}.png and
            // the next frame is dumped (a few times). The other shots are written every 300th present only.)
            static const bool flash = getenv("RX_VK_FLASH") && atoi(getenv("RX_VK_FLASH")) != 0;
            if (flash) {
                constexpr uint32_t W = 64, H = 36;
                auto small = std::make_shared<std::vector<uint8_t>>(W * H * 3);
                for (uint32_t y = 0; y < H; y++) {
                    const uint32_t y0 = (uint64_t)y * kShotH / H;
                    const uint32_t y1 = std::max(y0 + 1, (uint32_t)((uint64_t)(y + 1) * kShotH / H));
                    for (uint32_t x = 0; x < W; x++) {
                        const uint32_t x0 = (uint64_t)x * kShotW / W;
                        const uint32_t x1 = std::max(x0 + 1, (uint32_t)((uint64_t)(x + 1) * kShotW / W));
                        for (int ch = 0; ch < 3; ch++) {
                            uint64_t sum = 0, samples = 0;
                            // Partition the full image and count the samples actually visited. A partial
                            // stride must not brighten the cell or wrap its mean back through uint8.
                            for (uint32_t yy = y0; yy < y1; yy += 4)
                                for (uint32_t xx = x0; xx < x1; xx += 4) {
                                    sum += (*px)[((size_t)yy * kShotW + xx) * 4 + ch];
                                    samples++;
                                }
                            (*small)[(y * W + x) * 3 + ch] = (uint8_t)(sum / samples);
                        }
                    }
                }
                static std::shared_ptr<std::vector<uint8_t>> sa, sb, pa, pb;
                static int64_t present_b = -1;
                static int flashes_left = 400, dumps_left = getenv("RX_VK_FLASH_DUMPS") ? atoi(getenv("RX_VK_FLASH_DUMPS")) : 6;
                if (sa && sb && present_b == at_present - 1) {
                    // (RX_VK_FLASH_DIFF, RX_VK_FLASH_CELLS: a subtler flash; logged with how many cells went up, and where)
                    static const int fl_diff = getenv("RX_VK_FLASH_DIFF") ? atoi(getenv("RX_VK_FLASH_DIFF")) : 48;
                    static const int fl_cells = getenv("RX_VK_FLASH_CELLS") ? atoi(getenv("RX_VK_FLASH_CELLS")) : 40;
                    int hits = 0, up = 0, minx = W, maxx = -1, miny = H, maxy = -1, peak = 0;
                    uint64_t tab = 0, tac = 0;   // (camera motion: a and c differ as much as either from b; a flash: a ~ c)
                    for (uint32_t i = 0; i < W * H * 3; i++)
                        tab += std::abs((*sa)[i] - (*sb)[i]), tac += std::abs((*sa)[i] - (*small)[i]);
                    for (uint32_t i = 0; i < W * H; i++) {
                        int dab = 0, dbc = 0, dac = 0;
                        for (int ch = 0; ch < 3; ch++) {
                            dab = std::max(dab, std::abs((*sa)[i * 3 + ch] - (*sb)[i * 3 + ch]));
                            dbc = std::max(dbc, std::abs((*sb)[i * 3 + ch] - (*small)[i * 3 + ch]));
                            dac = std::max(dac, std::abs((*sa)[i * 3 + ch] - (*small)[i * 3 + ch]));
                        }
                        if (dab > fl_diff && dbc > fl_diff && dac < fl_diff / 3) {
                            hits++;
                            up += (*sb)[i * 3 + 1] > (*sa)[i * 3 + 1];
                            peak = std::max(peak, dab);
                            const int cx = (int)(i % W), cy = (int)(i / W);
                            minx = std::min(minx, cx), maxx = std::max(maxx, cx);
                            miny = std::min(miny, cy), maxy = std::max(maxy, cy);
                        }
                    }
                    // (RX_VK_FLASH_REGION=<level>: also while the picture moves, when the cells' test cannot hold: a 16x9 block of
                    // the picture whose mean brightness jumps by the level and comes back the next frame)
                    static const int fl_region = getenv("RX_VK_FLASH_REGION") ? atoi(getenv("RX_VK_FLASH_REGION")) : 0;
                    int region_hits = 0, region_peak = 0, region_at = -1;
                    if (fl_region)
                        for (uint32_t ry = 0; ry < 9; ry++)
                            for (uint32_t rx = 0; rx < 16; rx++) {
                                int m[3] = {0, 0, 0};
                                for (uint32_t y = ry * 4; y < ry * 4 + 4; y++)
                                    for (uint32_t x = rx * 4; x < rx * 4 + 4; x++) {
                                        const size_t o = (y * W + x) * 3 + 1;
                                        m[0] += (*sa)[o], m[1] += (*sb)[o], m[2] += (*small)[o];
                                    }
                                const int ab = (m[1] - m[0]) / 16, cb = (m[1] - m[2]) / 16, ac = std::abs(m[0] - m[2]) / 16;
                                if (((ab > fl_region && cb > fl_region) || (ab < -fl_region && cb < -fl_region)) &&
                                    ac * 2 < std::min(std::abs(ab), std::abs(cb))) {
                                    region_hits++;
                                    if (std::abs(ab) > std::abs(region_peak)) region_peak = ab, region_at = (int)(ry * 16 + rx);
                                }
                            }
                    if (region_hits && flashes_left > 0)
                        logf("vk: region flash at present %lld: %d regions, peak %+d at region %d,%d", (long long)present_b, region_hits,
                             region_peak, region_at % 16, region_at / 16);
                    if (((hits >= fl_cells && tac * 2 < tab) || region_hits) && flashes_left > 0) {
                        flashes_left--;
                        logf("vk: flash at present %lld: %d of %u cells differ from both neighbours, %d brighter, peak %d, "
                             "cells %d,%d-%d,%d (now present %lld, texture frame %llu)", (long long)present_b, hits, W * H, up,
                             peak, minx, miny, maxx, maxy, (long long)presents, (unsigned long long)texture_frame_no());
                        const std::string base = std::string(shots) + "/flash_" + std::to_string(present_b);
                        auto a0 = pa, b0 = pb, c0 = px;
                        std::thread([a0, b0, c0, base] {
                            write_png((base + "_a.png").c_str(), a0->data(), kShotW, kShotH);
                            write_png((base + "_b.png").c_str(), b0->data(), kShotW, kShotH);
                            write_png((base + "_c.png").c_str(), c0->data(), kShotW, kShotH);
                        }).detach();
                        if (dumps_left > 0) dumps_left--, dump_request(presents + 1);
                        static int records_left = 12;   // (RX_VK_FLASH_RECORD: the draws around it)
                        const uint64_t tf = (uint64_t)(present_b + (int64_t)texture_frame_no() - presents);
                        probe_log(tf);
                        if (records_left > 0) records_left--, draw_records_log(tf - 1, tf + 1), pass_traces_log(tf - 1, tf + 1);
                    }
                }
                sa = sb, pa = pb, sb = small, pb = px, present_b = at_present;
                if (at_present % 300) return;
            }
            std::string path = std::string(shots) + "/vk_" + std::to_string(1000000 + at_present).substr(1) + ".png";
            std::thread([px, path, at_present] {
                if (write_png(path.c_str(), px->data(), kShotW, kShotH))
                    logf("vk: present %lld written to %s", (long long)at_present, path.c_str());
            }).detach();
        };
        if (pending.on && (shot || completed() >= pending.value)) take(pending.value, pending.presents), pending.on = false;
        if (shot && made_src && made_map) {
            take(value, presents);
            invalidate_mapped(made_buf_alloc, (uint64_t)kShotW * kShotH * 4);
            char path[1024];
            snprintf(path, sizeof path, "%s/vk_%06lld_made.png", shots, (long long)presents);
            write_png(path, (const uint8_t*)made_map, kShotW, kShotH);
        } else if (shot) {
            pending = {true, value, presents, {}};
        }
        log_frame_stats();
    }
    if (held) {
        // (Triforce) the held picture again, with the overlays over it: through frame generation's display thread when it runs,
        // after the frames it has still to show; none to show, no present (the window keeps the picture it was given last).
        // Never without a window (no hold there: hold_step) and never a frame interpolated (held frames are not given to it)
        if (!src) return;
        if (framegen_on()) return framegen_queue_held(src, direct_view, sw, sh, show_crop);
        held_now.store(true, std::memory_order_relaxed);
        smooth_mine = true;   // ((Triforce) the game's own picture, for Frame pacing on the plain present: smooth_present)
        present_check_frame = presents;   // ((Triforce) RX_VK_PRESENT_CHECK)
        present_image(src, sw, sh, show_crop, direct_view);
        present_check_frame = 0;
        smooth_mine = false;
        held_now.store(false, std::memory_order_relaxed);
        return;
    }
    if (dev.offscreen || interpolated) return;
    smooth_mine = true;
    present_check_frame = presents;   // ((Triforce) RX_VK_PRESENT_CHECK: the game frame this present shows)
    present_dlssg_picture = dlssg_picture;   // ((Triforce) DLSS frame generation's picture without the HUD: present_image)
    present_image(src, sw, sh, crop, direct_view);
    present_dlssg_picture = false;   // (also where the present returned early: no other present takes it)
    present_check_frame = 0;
    smooth_mine = false;
}

} // namespace

// (Triforce) The hold of the last picture, for the passes that keep a history (vk_temporal.cpp, vk_dlssg.cpp): the last present
// held its frame (the next frame drawn starts its history anew), the present under way shows the held picture, and it is the
// first frame shown after a hold
bool present_held_last() { return held_last.load(std::memory_order_relaxed); }
bool present_hold_now() { return held_now.load(std::memory_order_relaxed); }
bool present_after_hold() { return after_hold_now.load(std::memory_order_relaxed); }

// (hookshot) RX_VK_FRAMELOG=<file>: every frame shown, the game's and the made ones, as they go to the screen, 320x180, while
// <file>.go exists (scripts/framelog.py finds the flashes). Taken at the last step and written on a thread of its own, so
// that the game keeps its speed: a shot of every frame at 1280x720 held it at 30 fps, where the flashes may not show.
// A record: u64 time (ns), u32 sequence, u32 kind (0 the game's, 1 made), 320x180 RGBA.
void exposure_log_dump(const char* why);   // (vk_draw.cpp)
void probe_dump_all(const char* why);
bool probe_serial();
namespace {
constexpr uint32_t kLogW = 320, kLogH = 180;
const char* framelog_path() {
    static const char* p = getenv("RX_VK_FRAMELOG");
    return p;
}
struct LogSlot {
    VkBuffer buf = VK_NULL_HANDLE;
    VmaAllocation alloc = nullptr;
    void* map = nullptr;
    bool used = false;
    int64_t at = 0;
    uint32_t seq = 0, kind = 0;
};
LogSlot log_slots[3];
VkImage log_image = VK_NULL_HANDLE;
VmaAllocation log_image_alloc = nullptr;
std::mutex log_mu;
std::condition_variable log_cv;
std::deque<std::vector<uint8_t>> log_queue;
std::atomic<int> log_state{0};   // 0: not tried; 1: complete sink; -1: disabled after a failure
void framelog_resources_drop() {
    for (LogSlot& l : log_slots) {
        if (l.buf) destroy_buffer(l.buf, l.alloc);
        l = LogSlot{};
    }
    if (log_image) destroy_image(log_image, log_image_alloc);
    log_image = VK_NULL_HANDLE;
    log_image_alloc = nullptr;
}
void framelog_write(FILE* f) {
    SetThreadDescription(GetCurrentThread(), L"mkw_vk frame log");
    for (;;) {
        std::vector<uint8_t> rec;
        {
            std::unique_lock lk(log_mu);
            log_cv.wait(lk, [] { return !log_queue.empty(); });
            rec = std::move(log_queue.front());
            log_queue.pop_front();
        }
        // ((Triforce, handoff §8) each record whole: the exit waits for one under way, and the log ends once it has begun)
        const file_writers::Writing writing;
        if (!writing) {
            fclose(f);
            return;
        }
        const size_t written = fwrite(rec.data(), 1, rec.size(), f);
        if (written != rec.size() || fflush(f) != 0) {
            {
                std::lock_guard lk(log_mu);
                log_state.store(-1, std::memory_order_release);
                log_queue.clear();   // (no worker remains to consume these; don't retain the queued CPU pictures)
            }
            logf("vk: frame log stopped: %s failed (wrote %zu of %zu bytes)", written == rec.size() ? "flush" : "write",
                 written, rec.size());
            fclose(f);
            return;
        }
    }
}
void framelog_enqueue(std::vector<uint8_t> rec) {
    std::lock_guard lk(log_mu);
    if (log_state.load(std::memory_order_acquire) > 0 && log_queue.size() < 512) {
        log_queue.push_back(std::move(rec));
        log_cv.notify_one();
    }
}
bool framelog_ready() {
    const int state = log_state.load(std::memory_order_acquire);
    if (state) return state > 0;
    log_state.store(-1, std::memory_order_release);
    if (!framelog_path()) return false;
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ci.extent = {kLogW, kLogH, 1};
    ci.mipLevels = ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (!create_image(ci, log_image, log_image_alloc)) {
        framelog_resources_drop();
        logf("vk: frame log disabled: the readback image could not be made");
        return false;
    }
    for (LogSlot& l : log_slots) {
        if (!create_buffer_cached((uint64_t)kLogW * kLogH * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, l.buf, l.alloc, &l.map) || !l.map) {
            framelog_resources_drop();
            logf("vk: frame log disabled: the complete mapped readback set could not be made");
            return false;
        }
    }
    FILE* f = fopen(framelog_path(), "wb");
    if (!f) {
        framelog_resources_drop();
        logf("vk: frame log disabled: cannot open %s", framelog_path());
        return false;
    }
    // Other presenters are serialized by present_image_mu. Publish before the worker can report a failure.
    log_state.store(1, std::memory_order_release);
    try {
        std::thread([f] { framelog_write(f); }).detach();
    } catch (const std::exception& e) {
        log_state.store(-1, std::memory_order_release);
        fclose(f);
        framelog_resources_drop();
        logf("vk: frame log disabled: writer thread could not start (%s)", e.what());
        return false;
    }
    logf("vk: the frame log writes every frame shown to %s", framelog_path());
    return true;
}
bool framelog_on() {
    static bool on = false;
    static int64_t next = 0;
    if (!framelog_path()) return false;
    const int64_t now = prof_now();
    if (now >= next) {
        next = now + 250000000;
        const std::string go = std::string(framelog_path()) + ".go";
        on = GetFileAttributesA(go.c_str()) != INVALID_FILE_ATTRIBUTES;
    }
    return on && framelog_ready();
}
/// ((Triforce) RX_VK_FRAMELOG_WINDOW=1) whether the frame log copies the window's image (present_image): asked for, and the
/// swapchain's images readable by a blit (their surface allows them as a transfer source, and their format as a blit source)
bool framelog_window_ok() {
    static const bool asked = getenv("RX_VK_FRAMELOG_WINDOW") && atoi(getenv("RX_VK_FRAMELOG_WINDOW")) != 0;
    if (!asked || !dev.surface || !dev.swapchain) return false;
    static uint64_t looked_gen = ~0ull;
    static bool ok = false;
    if (looked_gen != dev.swap_generation) {
        looked_gen = dev.swap_generation;
        VkSurfaceCapabilitiesKHR caps{};
        VkFormatProperties fp{};
        vkGetPhysicalDeviceFormatProperties(dev.physical, dev.swap_format, &fp);
        ok = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(dev.physical, dev.surface, &caps) == VK_SUCCESS &&
             (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) && (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT);
        logf("vk: frame log (RX_VK_FRAMELOG_WINDOW): %s", ok ? "the window's image, as it goes to the present"
                                                              : "the picture (the window's images cannot be read here)");
    }
    return ok;
}
/// ((Triforce VR, 12-17) RX_VK_FRAMELOG_XR=1, with the frame log and a headset: the headset's left picture as VR's present makes it
/// (vk_xr.cpp vk_xr_capture, framelog_xr_box) is logged instead of the game's: what the headset shows, not the window; =2 the right
/// eye's where a present has one
bool framelog_xr_on() {
    static const bool v = getenv("RX_VK_FRAMELOG_XR") && atoi(getenv("RX_VK_FRAMELOG_XR")) != 0;
    return v;
}
int framelog_xr_slot = -1;   // (present_image's log slot while vk_xr_capture records into its command buffer)
void framelog_collect(int slot) {
    LogSlot& l = log_slots[slot];
    if (!l.used) return;
    l.used = false;
    // present_image waited for this slot's fence; expose its GPU writes before the CPU copy.
    invalidate_mapped(l.alloc, (uint64_t)kLogW * kLogH * 4);
    std::vector<uint8_t> rec(16 + (size_t)kLogW * kLogH * 4);
    std::memcpy(rec.data(), &l.at, 8);
    std::memcpy(rec.data() + 8, &l.seq, 4);
    std::memcpy(rec.data() + 12, &l.kind, 4);
    std::memcpy(rec.data() + 16, l.map, (size_t)kLogW * kLogH * 4);
    {   // (a picture blown out to white: what the exposure was)
        const uint8_t* q = rec.data() + 16;
        uint64_t sum = 0;
        const size_t n = (size_t)kLogW * kLogH;
        for (size_t i = 0; i < n; i += 7) sum += q[i * 4 + 1];
        const uint64_t mean = sum / (n / 7 + 1);
        static uint64_t last_mean;
        if (mean > 225 && last_mean < 215 && l.kind == 0) {
            logf("vk: white frame: frame log sequence %u, present %lld, brightness %llu after %llu", l.seq, (long long)presents,
                 (unsigned long long)mean, (unsigned long long)last_mean);
            char line[700];
            int n2 = snprintf(line, sizeof line, "vk: white detail: textures made by present (now %lld):", (long long)made_ring_present);
            for (int k = 30; k >= 0 && n2 < 660; k--) {
                const int64_t at = made_ring_present - k;
                const uint64_t a = made_ring[(at - 1) & 31], b = made_ring[at & 31];
                if (b > a) n2 += snprintf(line + n2, sizeof line - n2, " -%d:%llu", k, (unsigned long long)(b - a));
            }
            logf("%s", line);
            exposure_log_dump("white frame");
            probe_dump_all("white frame");
        }
        if (l.kind == 0 && mean * 2 < last_mean && last_mean > 40) {   // (a picture gone dark for a frame, the HUD on it)
            static int dark_left = 6;
            if (dark_left > 0) {
                dark_left--;
                logf("vk: dark frame: frame log sequence %u, present %lld, brightness %llu after %llu", l.seq, (long long)presents,
                     (unsigned long long)mean, (unsigned long long)last_mean);
                char name[32];
                snprintf(name, sizeof name, "cond_%d.txt", dark_left);
                if (FILE* o = fopen(name, "w")) {
                    for (uint32_t i = 0; i < (1 << 15); i++) {
                        const CondNote& c = cond_ring[(cond_ring_at + i) % (1 << 15)];
                        if (c.addr)
                            fprintf(o, "%lld %#llx %d %llu %llu %d%c", (long long)c.present, (unsigned long long)c.addr, c.mode,
                                    (unsigned long long)c.x, (unsigned long long)c.y, c.on ? 1 : 0, 10);
                    }
                    fclose(o);
                }
                exposure_log_dump("dark frame");
                probe_dump_all("dark frame");
                pass_traces_log(texture_frame_no() - 7, texture_frame_no());
            }
        }
        {   // ((Triforce, a diagnostic) RX_VK_REGION_TRAP=1, with RX_VK_PASS_TRACE=1: the picture's bottom middle (where the
            // player's character stands in the lab's Market view) gone dark from one frame to the next, the rest as it was:
            // the last frames' passes and render conditions, to see what the dark frame's replay did not do. 8 a run
            static const bool trap = getenv("RX_VK_REGION_TRAP") != nullptr;
            if (trap && l.kind == 0) {
                uint64_t rs = 0, rn = 0;
                for (int y = kLogH * 5 / 6; y < kLogH; y += 2)
                    for (int x = kLogW * 3 / 8; x < kLogW * 6 / 8; x += 2) rs += q[((size_t)y * kLogW + (size_t)x) * 4 + 1], rn++;
                const uint64_t rm = rs / std::max<uint64_t>(rn, 1);
                static uint64_t last_rm;
                static int left = 8;
                if (left > 0 && last_rm > 30 && rm + 12 < last_rm && mean * 10 > last_mean * 8) {
                    left--;
                    logf("vk: region dark: frame log sequence %u, present %lld, texture frame %llu: its bottom middle %llu after %llu "
                         "(the whole picture %llu after %llu)", l.seq, (long long)presents, (unsigned long long)texture_frame_no(),
                         (unsigned long long)rm, (unsigned long long)last_rm, (unsigned long long)mean, (unsigned long long)last_mean);
                    char name[40];
                    snprintf(name, sizeof name, "region_cond_%d.txt", left);
                    if (FILE* o = fopen(name, "w")) {
                        for (uint32_t i = 0; i < (1 << 15); i++) {
                            const CondNote& c = cond_ring[(cond_ring_at + i) % (1 << 15)];
                            if (c.addr)
                                fprintf(o, "%lld %#llx %d %llu %llu %d%c", (long long)c.present, (unsigned long long)c.addr, c.mode,
                                        (unsigned long long)c.x, (unsigned long long)c.y, c.on ? 1 : 0, 10);
                        }
                        fclose(o);
                    }
                    pass_traces_log(texture_frame_no() - 7, texture_frame_no());
                }
                last_rm = rm;
            }
        }
        if (l.kind == 0) last_mean = mean;
    }
    static const bool drop = getenv("RX_VK_FRAMELOG_DROP") != nullptr;
    if (drop) return;
    framelog_enqueue(std::move(rec));
}
} // namespace
/// ((Triforce VR, 12-17) RX_VK_FRAMELOG_XR=1: the headset's left picture (vk_xr.cpp's box for this present, in layout) logged in
/// this present's slot, in the command buffer present_image records (vk_framelog_xr_box); the box left in its layout
void framelog_xr_box(VkCommandBuffer cb, VkImage img, VkImageLayout layout, uint32_t w, uint32_t h) {
    if (framelog_xr_slot < 0 || !cb || !img || !w || !h || !framelog_xr_on() || !framelog_on()) return;
    static uint32_t xseq;
    LogSlot& l = log_slots[framelog_xr_slot];
    image_barrier(cb, img, layout, VK_IMAGE_LAYOUT_GENERAL);   // (blit_crop reads GENERAL)
    image_barrier(cb, log_image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    blit_crop(cb, img, w, h, nullptr, log_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kLogW, kLogH);
    image_barrier(cb, log_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    const VkBufferImageCopy c{0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {kLogW, kLogH, 1}};
    vkCmdCopyImageToBuffer(cb, log_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, l.buf, 1, &c);
    capture_host_read_barrier(cb, l.buf, (VkDeviceSize)kLogW * kLogH * 4);
    image_barrier(cb, img, VK_IMAGE_LAYOUT_GENERAL, layout);
    l.used = true, l.at = host->now_ns(), l.seq = xseq++, l.kind = 0;
}
std::atomic<uint32_t> present_kind{0};   // (vk_framegen.cpp: 1 while a made frame goes out)

namespace {
// (Triforce, after NX2navi's pace_smooth: present_smooth.h) The Frame pacing row on the plain present, with
// RX_VK_PACE_SMOOTH (on unless =0): the game's own pictures (do_present marks its calls, smooth_mine), not frame generation's display
// thread's (its own pacing, RX_VK_PACE) nor those DLSS frame generation's Streamline shows on a pace of its own
PresentSmooth smooth{};                  // (present_image_mu; (Triforce) or the present thread's, while it has a present in hand)
struct { int64_t shown, waited, wait_ns, longest_ns; } smooth_ct{};   // (as smooth: since the last line)
bool smooth_wanted() {
    static const bool on = [] {
        // ((Triforce, 11-15) On by default, as NX2navi's pace_smooth: the lab's A/B at the Market (cap 240, Frame pacing on,
        // 2 runs each) gave the lowest frame-to-frame jitter (1.13 and 1.10 ms against 1.18 to 1.26), no frame rate cost and
        // better worst frames. RX_VK_PACE_SMOOTH=0: off)
        const char* e = getenv("RX_VK_PACE_SMOOTH");
        return !(e && *e && atoi(e) == 0);
    }();
    // ((Triforce) the Steady frame rate row holds the game's pictures to its period whatever the Frame pacing row and the
    // switch say: pace::steady_floor_ns, 0 without it; present_smooth.h present_smooth_paced_at)
    return smooth_mine && !framegen_on() && !dlssg::active() && ((on && opts.pace != 0) || pace::steady_floor_ns() > 0);
}
/// Until host->now_ns() reads at: the high-resolution timer to 0.6 ms before it (for a wait of 1.6 ms or more; the timer
/// wakes up to about 0.5 ms late: host/pace_wait.h), the rest yielded away
void smooth_wait_until(int64_t at) {
    static thread_local HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    const int64_t left = at - host->now_ns();
    if (timer && left >= 1600000) {
        LARGE_INTEGER d;
        d.QuadPart = -((left - 600000) / 100);   // (relative, 100 ns units)
        if (SetWaitableTimerEx(timer, &d, 0, nullptr, nullptr, nullptr, 0)) WaitForSingleObject(timer, INFINITE);
    }
    while (host->now_ns() < at)
        if (!SwitchToThread()) YieldProcessor();
}
/// Where the picture under way goes out, in present_image after its blit's submit and before its present: an early one
/// waits for the floor with the queue's lock let go (qk), and every one's time is noted for the recent interval. A line
/// every 1200 pictures says how many waited and how long
void smooth_present(std::unique_lock<QueueMutex>& qk) {
    if (lab_ab::on("nopace")) return;   // (lab: no wait in these phases)
    if (!smooth_wanted()) {
        if (smooth.last_ns) present_smooth_reset(&smooth);   // (the next time it is on starts afresh)
        return;
    }
    const int64_t paced = pace::steady_floor_ns();   // ((Triforce) the Steady frame rate row's period, 0 without it)
    const int64_t now = host->now_ns(), at = present_smooth_paced_at(&smooth, now, paced);
    if (at > now) {
        if (qk.owns_lock()) qk.unlock();   // ((Triforce) on the present thread it was never taken)
        smooth_wait_until(at);
        if (paced) pace::steady_held(host->now_ns() - now);   // ((Triforce) the host measures what frames need without it)
        smooth_ct.waited++, smooth_ct.wait_ns += at - now, smooth_ct.longest_ns = std::max(smooth_ct.longest_ns, at - now);
    }
    present_smooth_shown(&smooth, host->now_ns());
    if (++smooth_ct.shown >= 1200) {
        logf("vk: frame pacing: %lld of %lld pictures waited for %s (%.2f ms), %.2f ms on average, %.2f ms the longest "
             "(RX_VK_PACE_SMOOTH)", (long long)smooth_ct.waited, (long long)smooth_ct.shown,
             paced ? "the steady frame rate's period" : "seven eighths of the recent interval", paced ? paced / 1e6 : smooth.avg_ns / 1e6,
             smooth_ct.waited ? smooth_ct.wait_ns / 1e6 / smooth_ct.waited : 0.0, smooth_ct.longest_ns / 1e6);
        smooth_ct = {};
    }
}

// ---- (Triforce) RX_VK_PRESENT_CHECK=1 (diagnostic, off by default): what each present puts in the window, checked at the present
// itself. The frame log (RX_VK_FRAMELOG) copies the picture inside the blit's command buffer, so it cannot see a present that shows
// another image than the one its blit wrote. Each of the swapchain's images is followed from its acquire (present_image, or the present
// thread's acquire ahead) to its blit (present_image's submit, numbered) to its present (present_out): a present of an image that was
// not blitted for it, of a swapchain made again since its blit, out of the order the blits were made in, of a game frame older than
// one shown before it, and a blit into an image not acquired, are each counted as a present that is not its own finished frame (the
// "flash counter"). Also counted, apart: presents asked for while their blit was still on the GPU (the present waits for its
// semaphore, so this is allowed; with Threaded rendering's held presents it is never so), and blits made with a queue of the replay
// stopped at a wait. A line every 600 presents; the first 24 faults each logged with their numbers
struct PresentCheck {
    static constexpr int kImages = 16;
    enum State : uint8_t { kFree = 0, kAcquired, kBlitted };
    std::mutex mu;
    uint64_t generation = 0;            // (the swapchain the states below belong to)
    State state[kImages] = {};
    uint64_t image_ticket[kImages] = {};   // (the blit that wrote it)
    uint64_t tickets = 0;               // (blits numbered)
    uint64_t last_presented = 0;        // (the last present's blit)
    int64_t last_frame = 0;             // (the last game frame presented, do_present's count)
    int64_t presents = 0, not_acquired = 0, not_this_blit = 0, chain_gone = 0, out_of_order = 0, frame_back = 0;
    int64_t blit_on_gpu = 0, blit_stopped = 0, acquired_twice = 0;
    int told = 0;
    void reset_for(uint64_t gen) {
        if (gen == generation) return;
        generation = gen;
        std::memset(state, 0, sizeof state);
    }
    int64_t faults() const { return not_acquired + not_this_blit + chain_gone + out_of_order + frame_back; }
};
PresentCheck present_check;
bool present_check_on() {
    static const bool v = [] {
        const char* e = getenv("RX_VK_PRESENT_CHECK");
        const bool on = e && *e && atoi(e) != 0;
        if (on) logf("vk: present check on (RX_VK_PRESENT_CHECK): each present's image followed from its acquire to its present");
        return on;
    }();
    return v;
}
void present_check_fault(const char* what, uint32_t index, uint64_t ticket, int64_t frame) {
    PresentCheck& c = present_check;
    if (c.told++ < 24)
        logf("vk: present check: %s (image %u, blit %llu, frame %lld, present %lld)", what, index, (unsigned long long)ticket,
             (long long)frame, (long long)c.presents);
}
/// (an image acquired: present_image's acquire, or the present thread's ahead)
void present_check_acquired(uint32_t index, uint64_t gen) {
    if (!present_check_on() || index >= (uint32_t)PresentCheck::kImages) return;
    std::lock_guard lk(present_check.mu);
    present_check.reset_for(gen);
    if (present_check.state[index] != PresentCheck::kFree) present_check.acquired_twice++;
    present_check.state[index] = PresentCheck::kAcquired;
}
/// (present_image, right before the blit's submit) its number, for the present to name
uint64_t present_check_blit(uint32_t index, uint64_t gen, bool stopped) {
    if (!present_check_on() || index >= (uint32_t)PresentCheck::kImages) return 0;
    PresentCheck& c = present_check;
    std::lock_guard lk(c.mu);
    c.reset_for(gen);
    const uint64_t t = ++c.tickets;
    if (c.state[index] != PresentCheck::kAcquired) c.not_acquired++, present_check_fault("a blit into an image not acquired", index, t, present_check_frame);
    if (stopped) c.blit_stopped++;
    c.state[index] = PresentCheck::kBlitted;
    c.image_ticket[index] = t;
    return t;
}
/// (present_out, right before vkQueuePresentKHR) blit: present_check_blit's number; frame: the game frame (0 none); done: the
/// blit's fence
void present_check_present(uint32_t index, uint64_t gen, uint64_t blit, int64_t frame, VkFence done) {
    if (!present_check_on() || !blit || index >= (uint32_t)PresentCheck::kImages) return;
    const bool on_gpu = done && vkWaitForFences(dev.device, 1, &done, VK_TRUE, 0) == VK_TIMEOUT;
    PresentCheck& c = present_check;
    std::lock_guard lk(c.mu);
    c.presents++;
    if (gen != dev.swap_generation || gen != c.generation) c.chain_gone++, present_check_fault("a present to a swapchain made again since its blit", index, blit, frame);
    else if (c.state[index] != PresentCheck::kBlitted || c.image_ticket[index] != blit)
        c.not_this_blit++, present_check_fault("a present of an image another blit wrote, or none", index, blit, frame);
    if (blit <= c.last_presented) c.out_of_order++, present_check_fault("a present out of its blits' order", index, blit, frame);
    if (frame && frame <= c.last_frame) c.frame_back++, present_check_fault("a game frame shown after a later one", index, blit, frame);
    if (on_gpu) c.blit_on_gpu++;
    if (gen == c.generation) c.state[index] = PresentCheck::kFree;
    c.last_presented = std::max(c.last_presented, blit);
    if (frame) c.last_frame = std::max(c.last_frame, frame);
    if (c.presents % 600 == 0)
        logf("vk: present check (RX_VK_PRESENT_CHECK), %lld presents: %lld not their own finished frame (%lld blits into an image not "
             "acquired, %lld images another blit wrote, %lld to a swapchain made again, %lld out of order, %lld game frames older than "
             "one shown); %lld asked while their blit was on the GPU, %lld blits with a queue stopped at a wait, %lld images acquired "
             "twice", (long long)c.presents, (long long)c.faults(), (long long)c.not_acquired, (long long)c.not_this_blit,
             (long long)c.chain_gone, (long long)c.out_of_order, (long long)c.frame_back, (long long)c.blit_on_gpu,
             (long long)c.blit_stopped, (long long)c.acquired_twice);
}

// ---- (Triforce) The present thread (present_thread.h), RX_VK_PRESENT_THREAD (on unless =0): a present of the game's records
// and submits its blit on the presenting thread as before, then hands its last step (present_out: the pacing's wait and the
// present call) to a thread of its own and returns; the next present_image waits for it first
/// What present_out needs of a present: the swapchain's image, and whether the picture is the game's (smooth_mine)
struct PresentOut {
    uint32_t index = 0;
    bool smooth = false;
    // ((Triforce) RX_VK_PRESENT_CHECK: its blit's number, game frame and swapchain; and Threaded rendering's held present: the
    // blit's fence, waited for before the present (present_hold_for_blit))
    uint64_t blit = 0;
    int64_t frame = 0;
    uint64_t gen = 0;
    VkFence done = VK_NULL_HANDLE;
    // ((Triforce, 12-03) AMD Anti-Lag 2: the frame's index at the hand-over (antilag_frame; 0: none), which the present thread
    // gives as the present stage's, the next frame's input stage being given by then (present_thread.h)
    uint64_t antilag = 0;
};
present_thread::Handoff<PresentOut> present_hand;
/// The presents' figures for the 120-present line (present_thread_line) and the stall line, counted from the start
struct PresentFigures {
    std::atomic<int64_t> games{0}, games_ns{0};   // (the game's pictures and present_image's time for them on the presenting thread)
    std::atomic<int64_t> handed{0};               // (of them, those handed to the present thread)
    std::atomic<int64_t> waits{0}, wait_ns{0}, wait_max_ns{0};   // (present_image's waits for the present before, every caller's)
    std::atomic<int64_t> outs{0}, paced_ns{0}, call_ns{0}, call_max_ns{0};   // (present_out: the pacing's wait, the present call)
} present_fig;
void fig_max(std::atomic<int64_t>& m, int64_t v) {
    int64_t was = m.load(std::memory_order_relaxed);
    while (v > was && !m.compare_exchange_weak(was, v, std::memory_order_relaxed)) {}
}
bool present_thread_on() {
    static const bool on = [] {
        // ((Triforce, 11-16) Off by default: the lab's Market runs showed no gain (on 91.9 / 92.1 fps, off 89.4 / 93.6), and
        // the frame trace left only ~0.09 ms of present work on the game's thread. RX_VK_PRESENT_THREAD=1 on)
        // ((Triforce) unset: Threaded rendering's present thread (threaded_rendering.h; Auto by default, Off as before)
        const char* e = getenv("RX_VK_PRESENT_THREAD");
        const bool v = e && *e ? atoi(e) == 1 : threaded_on();
        logf("vk: the game's presents go out %s (RX_VK_PRESENT_THREAD%s)", v ? "from a present thread of their own: the presenting "
             "thread records and submits the blit and goes on" : "from the presenting thread",
             v ? (e && *e ? "=1 asked" : " unset: Threaded rendering") : "=1: a present thread");
        return v;
    }();
    return on;
}
/// This present goes out from the present thread: one of the game's pictures, with none of the presents of their own
bool acquire_ahead_wanted();   // ((Triforce, 11-23) below, with the acquire's fence)
bool present_thread_wanted() {
    // (Triforce, 11-23) and with the next image acquired ahead (acquire_ahead_wanted), which only the present thread can do off the
    // frame's path. RX_VK_PRESENT_THREAD=0: never
    static const bool never = [] {
        const char* e = getenv("RX_VK_PRESENT_THREAD");
        return e && *e && atoi(e) == 0;
    }();
    const bool on = present_thread_on() || (!never && acquire_ahead_wanted());
    // ((Triforce, 12-03) AMD Anti-Lag 2 keeps the presents here unless RX_VK_ANTILAG_THREAD=1: each then carries its frame's index)
    static const bool antilag_off = present_thread_antilag_off(getenv("RX_VK_ANTILAG_THREAD")) != 0;
    return present_thread_use(on, smooth_mine, framegen_on(), dlssg::active(), antilag_off && antilag_running()) != 0;
}
/// present_image's first step (present_image_mu held): the present handed over before this one out
void present_thread_settle() {
    const int64_t ns = present_hand.settle();
    if (ns < 0) return;
    present_fig.waits.fetch_add(1, std::memory_order_relaxed), present_fig.wait_ns.fetch_add(ns, std::memory_order_relaxed);
    fig_max(present_fig.wait_max_ns, ns);
}
/// present_image's time on the presenting thread, for the game's pictures
void present_note_game(int64_t ns) {
    if (!smooth_mine) return;
    present_fig.games.fetch_add(1, std::memory_order_relaxed), present_fig.games_ns.fetch_add(ns, std::memory_order_relaxed);
}
int64_t present_waited_ns() { return present_fig.wait_ns.load(std::memory_order_relaxed); }
} // namespace

static void present_out(const PresentOut& o, std::unique_lock<QueueMutex>& qk, bool on_thread);

namespace {
// ---- (Triforce) Threaded rendering's held present (threaded_rendering.h), on the present thread: a present is asked for only once
// its blit is done on the GPU, the frame's picture whole in the window's image, as the design it comes from makes its presents
// (its presenter waits for the copy's fence, then presents). Without it the present went to the driver at once, its blit still
// queued behind the frame's work (Vulkan allows it: the present waits for the blit's semaphore), and the owner saw whole-screen
// flashes with the row On that the frame log (copied inside the blit) never showed: the window had been covered and shown again,
// and a trial was switching the replay's helper threads. Which step the driver got wrong is not known; this takes the present
// out of that state, as the design it comes from does. The wait is the fence's, in 100 ms steps: a device lost ends it,
// and after 4 s (a GPU that stopped) the present is not made. One present out at most, as before (present_thread_settle): the
// game is never further ahead than it was. RX_VK_PRESENT_HOLD=0: off (as before Threaded rendering); with the row Off: never
VkResult present_out_res = VK_SUCCESS;   // (the present thread's last present_out: its vkQueuePresentKHR's result; VK_NOT_READY: not made)
bool present_hold_on() {
    static const bool v = [] {
        const char* e = getenv("RX_VK_PRESENT_HOLD");
        const bool on = e && *e ? atoi(e) != 0 && threaded_on() : threaded_on();
        if (on) logf("vk: Threaded rendering's presents are held until their blit is done on the GPU (RX_VK_PRESENT_HOLD=0: not)");
        return on;
    }();
    return v;
}
struct PresentHoldFigures {   // (the present thread's alone: a line every 600 holds)
    int64_t held = 0, waited = 0, wait_ns = 0, longest_ns = 0, given_up = 0;
} present_hold_fig;
/// (the present thread) the blit's fence `done` signalled; false when the present is not to be made (4 s, or no fence: never false)
bool present_hold_for_blit(VkFence done) {
    if (!done) return true;
    const auto t0 = std::chrono::steady_clock::now();
    bool ok = false;
    {
        const ::gpu_wait_kinds::Exclude pacing;   // (the frame's own GPU work, already counted where the game waits for it)
        for (int step = 0; step < 40; step++) {
            const VkResult r = vkWaitForFences(dev.device, 1, &done, VK_TRUE, 100000000ull);
            if (r == VK_SUCCESS) { ok = true; break; }
            if (r == VK_ERROR_DEVICE_LOST) device_lost();
            if (r != VK_TIMEOUT) break;
        }
    }
    const int64_t ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
    PresentHoldFigures& f = present_hold_fig;
    f.held++, f.wait_ns += ns, f.longest_ns = std::max(f.longest_ns, ns);
    if (ns > 50000) f.waited++;
    if (!ok) {
        f.given_up++;
        static int told;
        if (told++ < 4) logf("vk: present thread: a frame's blit not done in 4 s: its present not made (Threaded rendering)");
    }
    if (f.held % 600 == 0) {
        logf("vk: Threaded rendering's held presents (600): %lld waited for their blit on the GPU, %.3f ms each on average, the "
             "longest %.2f ms; %lld not made", (long long)f.waited, f.wait_ns / 600.0 / 1e6, f.longest_ns / 1e6, (long long)f.given_up);
        f = {};
    }
    return ok;
}
void acquire_ahead();   // ((Triforce, 11-23) RX_VK_ACQUIRE_AHEAD: below, with the acquire's fence)
void present_thread_main() {
    SetThreadDescription(GetCurrentThread(), L"mkw_vk present");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);   // (as frame generation's display thread)
    // ((Triforce) RX_VK_RECORDER_PARTS: its blit was submitted before the hand-over, and its present and acquire name no part: it
    // never waits for the parts handed to the recorder, at its waits or the queue's lock. Nothing without the hand-off)
    rec::Settled settled;
    for (;;) {
        const PresentOut o = present_hand.take();
        smooth_mine = o.smooth;   // (smooth_wanted: this thread's own mark)
        antilag_present_frame = o.antilag;   // ((Triforce, 12-03) AMD Anti-Lag 2: the present stage its frame's, not the next's)
        {
            std::unique_lock<QueueMutex> qk(dev.present_mu, std::defer_lock);
            present_out(o, qk, true);
        }
        // ((Triforce, 11-23) the next frame's image, while the presenting thread replays that frame. (Triforce) With Threaded
        // rendering's held presents only after a present made as it is, as the design it comes from asks for its next image: one out
        // of date or suboptimal has the next present_image make the swapchain again, one not made leaves its image held)
        if (!present_hold_on() || present_out_res == VK_SUCCESS) acquire_ahead();
        smooth_mine = false;
        present_hand.done();
    }
}
/// The rest of this present to the present thread (started at the first)
void present_thread_hand(const PresentOut& o) {
    static std::once_flag started;
    std::call_once(started, [] { ::mkwvk::cxx_escape::spawn_needed("presenter", present_thread_main); });
    present_fig.handed.fetch_add(1, std::memory_order_relaxed);
    present_hand.hand(o);
}
/// The 120-present line: where the game's presents went out, what the presenting thread waited for, and the present's own
/// last step (on whichever thread it ran)
void present_thread_line() {
    static int64_t l_games, l_games_ns, l_handed, l_waits, l_wait_ns, l_outs, l_paced, l_call;
    const int64_t games = present_fig.games.load(), games_ns = present_fig.games_ns.load(), handed = present_fig.handed.load();
    const int64_t waits = present_fig.waits.load(), wait_ns = present_fig.wait_ns.load(), outs = present_fig.outs.load();
    const int64_t paced = present_fig.paced_ns.load(), call = present_fig.call_ns.load();
    const int64_t wait_max = present_fig.wait_max_ns.exchange(0), call_max = present_fig.call_max_ns.exchange(0);
    if (outs == l_outs && games == l_games) return;
    logf("vk: a frame's present: %lld of %lld of the game's pictures went out from the present thread (RX_VK_PRESENT_THREAD); the "
         "presenting thread %.2f ms in it, %.2f ms of that waiting for the present before (%lld times, the longest %.2f ms); "
         "%lld presents: the pacing's wait %.2f ms, the present call %.2f ms (the longest %.2f ms)",
         (long long)(handed - l_handed), (long long)(games - l_games), (games_ns - l_games_ns) / 120.0 / 1e6,
         (wait_ns - l_wait_ns) / 120.0 / 1e6, (long long)(waits - l_waits), wait_max / 1e6, (long long)(outs - l_outs),
         (paced - l_paced) / 120.0 / 1e6, (call - l_call) / 120.0 / 1e6, call_max / 1e6);
    l_games = games, l_games_ns = games_ns, l_handed = handed, l_waits = waits, l_wait_ns = wait_ns, l_outs = outs;
    l_paced = paced, l_call = call;
}
} // namespace

// ---- (Triforce) RX_VK_ACQUIRE_FENCE, on by default; =0: as before. The swapchain's image waited for on the CPU, not on the
// replay's queue: the acquire signals a fence, and present_image waits for it, at most 250 ms, before it records anything for
// the image; the blit's submit then waits for nothing. AMD's Windows driver returns from the acquire at once, the image not yet
// free: with the window covered the blit's wait for the acquire's semaphore held the queue, every later submit of the replay
// queued behind it, and the game froze for as long as the cover (its write-back waits timed out). An image not back in time
// is held: no frame is shown, the game goes on, and later presents look at it again (without waiting) instead of acquiring
// another. A swapchain made again abandons a held image's fence (a new one for the next acquire). With DLSS frame generation
// the semaphore as before: Streamline's acquire hook has not been tried with a fence
namespace {
bool acquire_fence_on() {
    static const bool v = [] {
        const char* e = getenv("RX_VK_ACQUIRE_FENCE");
        return !e || atoi(e) != 0;
    }();
    return v;
}
struct HeldImage {
    bool on = false;
    uint32_t index = 0;
    uint64_t generation = 0;   // (dev.swap_generation of the swapchain it came from)
    int presents = 0;          // (the presents that found it not free yet)
    bool logged = false;       // (its hold logged: the first 16 are)
    bool free = false;         // ((Triforce, 11-23) acquired ahead and waited free already: acquire_ahead; its fence reset)
    int64_t since_ns = 0;      // (when present_image first found it not free, steady clock; 0: not yet: held_remake_due)
};
HeldImage held_image;                         // (present_image_mu)
VkFence acquire_fence_now = VK_NULL_HANDLE;   // (present_image_mu; unsignaled whenever no acquire signals it)
int held_logged = 0;
// (Triforce) An image held this long is taken as never coming back, and the swapchain is made again: then twice as long, and
// at most 4 s, between the remakes that brought none back. With frame generation on an RX 9070 XT (Windows, full screen) an
// image held after Alt+Tab was not given back once the game was in front again either, until F11 made the swapchain again:
// the game and its sound went on, its picture stayed as it was. The system lets an image go when another is shown, and while
// one is held nothing else is presented, so nothing ever let it go. A new swapchain's images are all free; while the window
// stays hidden its first image is held again, and the remakes are kept far apart
constexpr int64_t kHeldRemakeNs = 1000000000ll;
int held_remakes = 0, held_remakes_said = 0;   // (present_image_mu: swapchains made again for holds since an image last came back; the first 16 said)
/// Whether an image held for held_ns, after `remakes` swapchains made again for holds that brought no image back, is let go
/// with its swapchain
bool held_remake_due(int64_t held_ns, int remakes) {
    return held_ns >= kHeldRemakeNs << (remakes < 2 ? remakes : 2);
}
/// The fence the next acquire signals (made the first time, and after an abandoned one); VK_NULL_HANDLE: none could be made
VkFence acquire_fence() {
    if (!acquire_fence_now) {
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (vkCreateFence(dev.device, &fi, nullptr, &acquire_fence_now) != VK_SUCCESS) acquire_fence_now = VK_NULL_HANDLE;
    }
    return acquire_fence_now;
}
/// A held image of a swapchain made again since: let go, its fence abandoned (an acquire of the old swapchain may still
/// signal it, so it is neither reset nor destroyed)
void held_image_drop() {
    held_image = {};
    acquire_fence_now = VK_NULL_HANDLE;
}
/// Whether the image just acquired, or the one held, is free: its fence waited for up to timeout_ns, and reset once signaled
/// for the next acquire. VK_TIMEOUT: not yet
VkResult image_free(uint64_t timeout_ns) {
    // ((Triforce, 11-23) the image back from the compositor at its refresh: pacing, not the GPU's work, so not in the host's waits
    // for the GPU (gpu_wait_kinds.h) that the dynamic resolution's clock reads, ts_dyn_present)
    const ::gpu_wait_kinds::Exclude compositor;
    VkResult r = gpu_timed("the acquire's fence", [&] { return vkWaitForFences(dev.device, 1, &acquire_fence_now, VK_TRUE, timeout_ns); });
    if (r == VK_SUCCESS) r = vkResetFences(dev.device, 1, &acquire_fence_now);
    return r;
}
// ((Triforce, 11-22, the performance audit's PRESENT-45, after Source A's) a present on the present thread answered that the
// window's surface is lost (present_out): the next present_image, the thread that makes the swapchain, lets it go)
std::atomic<bool> surface_lost_noted{false};
// ---- (Triforce, 11-23) RX_VK_ACQUIRE_AHEAD: the next frame's swapchain image acquired, and waited free, on the present thread
// right after its present, while the presenting thread replays that frame. On an RX 6700 XT (AMD's Windows driver, 26.11.2) the
// image's wait in present_image (image_free, the pacing's wait in the present line) took 2.4 to 4.2 ms of every frame with the
// game the frame's limit at 45 to 52 fps, and the profile put 16% of the presenting thread in it: AMD presents through DXGI,
// and an image comes back with the compositor's next refresh. Ahead, the wait overlaps the replay, and present_image finds the
// image held and free (held_image.free) and records its blit at once. Held images keep their rules: a swapchain made again
// drops it (present_image's generation check), and one not free in 250 ms is held as before and looked at by the next present.
// Only on the present thread (present_thread_wanted turns it on for this: the wait on the presenting thread itself would gain
// nothing), with the acquire's fence (RX_VK_ACQUIRE_FENCE), without DLSS frame generation, on AMD's Windows driver; not while a
// resize or a lost surface waits for present_image, which makes the swapchain. RX_VK_ACQUIRE_AHEAD=0: off, =1: on any card
// ((Triforce) With Threaded rendering (threaded_rendering.h) on every card and system, as the design asks for its present
// thread: after each present the next image is asked for there, with a zero timeout (acquire_ahead_now) where it was not on
// before, so that a driver which waits in the acquire itself (NVIDIA's, Mesa's) answers at once, with an image or with none,
// and never holds the present thread. Not under FIFO (V-Sync On, or the window's only mode: the acquire is what paces there)
// nor with frame generation (presents of its own). Measured on a renderer of the same base: AMD's Windows driver in a window,
// the present's wait for its image 2.3-2.7 ms a frame against 0.24 with it, +7.9% fps (RX 9070 XT, 26.11.2, 1280x720 on a
// 144 Hz desktop); an RTX 3090 on Linux in a 2560x1440 window +3.8% fps by median. RX_VK_ACQUIRE_AHEAD=0: off either way)
bool acquire_ahead_threaded() {
    static const bool v = threaded_on();
    if (!v || framegen_on()) return false;
    const int mode = swapchain_present_mode();
    return mode == present_mode::kMailbox || mode == present_mode::kImmediate;
}
bool acquire_ahead_wanted() {
    static const int asked = [] {
        const char* e = getenv("RX_VK_ACQUIRE_AHEAD");
        return e && *e ? atoi(e) : -1;
    }();
    if (asked == 0 || !acquire_fence_on() || dlssg::active()) return false;
#ifdef _WIN32
    if (asked > 0 || dev.props.vendorID == 0x1002) return true;
#endif
    return acquire_ahead_threaded();
}
/// The acquire's timeout ahead: as before (no limit) where it was on before Threaded rendering (AMD's Windows driver,
/// RX_VK_ACQUIRE_AHEAD=1); 0 where only Threaded rendering turns it on
uint64_t acquire_ahead_timeout() {
#ifdef _WIN32
    const char* e = getenv("RX_VK_ACQUIRE_AHEAD");
    if ((e && *e && atoi(e) > 0) || dev.props.vendorID == 0x1002) return UINT64_MAX;
#endif
    return 0;
}
struct AcquireAheadFigures {   // (the present thread's alone: the line every 600 acquires)
    int64_t acquired = 0, free = 0, held = 0, skipped = 0, wait_ns = 0;
} acquire_ahead_fig;
void acquire_ahead() {
    if (!acquire_ahead_wanted()) return;
    // (no lock: every present_image settles this thread's work first (present_thread_settle, present_image_mu held) before it
    // looks at held_image, and hands the next present over only after its own use of the image; between the hand-over and the
    // next settle this thread alone touches held_image and the fence. present_image_mu here would deadlock with that settle)
    if (held_image.on || !dev.swapchain || dev.swap_resize.load(std::memory_order_acquire) ||
        surface_lost_noted.load(std::memory_order_acquire)) {
        acquire_ahead_fig.skipped++;
        return;
    }
    const VkFence fence = acquire_fence();
    if (!fence) return;
    uint32_t index = 0;
    const VkResult res = vkAcquireNextImageKHR(dev.device, dev.swapchain, acquire_ahead_timeout(), VK_NULL_HANDLE, fence, &index);
    if (res == VK_ERROR_DEVICE_LOST) device_lost();
    // (out of date, a lost surface: present_image's to handle, as before; none at once with the zero timeout (VK_NOT_READY,
    // VK_TIMEOUT): the fence untouched, present_image acquires as without this)
    if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR) {
        acquire_ahead_fig.skipped++;
        return;
    }
    present_check_acquired(index, dev.swap_generation);   // ((Triforce) RX_VK_PRESENT_CHECK)
    const auto w0 = std::chrono::steady_clock::now();
    const VkResult ready = image_free(250000000ull);
    if (ready == VK_ERROR_DEVICE_LOST) device_lost();
    acquire_ahead_fig.wait_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - w0).count();
    held_image = {true, index, dev.swap_generation, 0, false, ready == VK_SUCCESS};
    acquire_ahead_fig.acquired++, (ready == VK_SUCCESS ? acquire_ahead_fig.free : acquire_ahead_fig.held)++;
    if (acquire_ahead_fig.acquired % 600 == 0) {
        logf("vk: the next image acquired ahead on the present thread (RX_VK_ACQUIRE_AHEAD), 600 presents: %lld free when looked at "
             "(its wait %.2f ms on average, off the frame's path), %lld not free in 250 ms (held), %lld left to present_image",
             (long long)acquire_ahead_fig.free, acquire_ahead_fig.wait_ns / 600.0 / 1e6, (long long)acquire_ahead_fig.held,
             (long long)acquire_ahead_fig.skipped);
        acquire_ahead_fig = {};
    }
}
} // namespace

// (hookshot) One thread in here at a time; the queue's own lock (dev.present_mu, the replay's submits take it too) is held only
// for the submit and the present. Held over vkAcquireNextImageKHR and the fence, it stopped the replay's submits for as long as
// the swapchain had no image free, twice a frame with frame interpolation.
std::mutex present_image_mu;
void present_image(VkImage src, uint32_t sw, uint32_t sh, const int crop[4], VkImageView view) {
    struct Timed {   // (Triforce: the present's own time, the lock's wait with it, for the stall line)
        std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
        ~Timed() {
            const int64_t ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
            stall_ct.present_ns.fetch_add(ns, std::memory_order_relaxed);
            present_note_game(ns);   // ((Triforce) and the game's pictures' apart, for the present's 120-present line)
        }
    } timed;
    std::lock_guard lk(present_image_mu);
    present_thread_settle();   // ((Triforce) RX_VK_PRESENT_THREAD: the present handed to the present thread before this one out first)
    // ((Triforce, 11-22, the performance audit's PRESENT-45, after Source A's) that present found the window's surface lost:
    // what hangs on it is let go here, and the check below (no swapchain) makes a surface and a swapchain again)
    if (surface_lost_noted.exchange(false, std::memory_order_acq_rel)) {
        std::lock_guard qk(dev.present_mu);
        invalidate_lost_surface();
    }
    static int hdr_was = -1;   // (the Insert menu's HDR as the swapchain was made for it; -1: not yet looked at)
    const bool hdr_changed = hdr_was >= 0 && hdr_was != opts.hdr;   // (turned on or off: the swapchain's format)
    if (hdr_was < 0) hdr_was = opts.hdr;
    // (Triforce) and the Insert menu's VSync: the swapchain's present mode (vk_main.cpp create_swapchain, present_mode.h)
    static int vsync_was = -1;
    const bool vsync_changed = vsync_was >= 0 && vsync_was != opts.vsync;
    if (vsync_was < 0) vsync_was = opts.vsync;
    const uint64_t want = dev.swap_resize.exchange(0, std::memory_order_acquire);
    if (want || !dev.swapchain || reflex_swapchain_stale() || hdr_changed || vsync_changed) {   // (resized, gone, Reflex, HDR or VSync changed)
        std::lock_guard qk(dev.present_mu);
        const uint32_t width = want ? (uint32_t)(want >> 32) : dev.swap_extent.width;
        const uint32_t height = want ? (uint32_t)want : dev.swap_extent.height;
        if (!create_swapchain(width, height)) {
            // Retry without replacing a newer resize published while recreation was in progress.
            uint64_t empty = 0;
            dev.swap_resize.compare_exchange_strong(empty, ((uint64_t)width << 32) | height,
                                                   std::memory_order_release, std::memory_order_relaxed);
            return;   // (the old swapchain may already be retired; do not acquire or reset a frame fence)
        }
        hdr_was = opts.hdr, vsync_was = opts.vsync;
    }
    if (src) {   // (the Window scaling filter's row: whether the window is the picture's size. Only the game's frames and the
                 // made ones: the start-up screen (no src) is drawn at the window's own size, which made the row read "Not
                 // needed" while the game's output was another size; until the first frame the size is not known: needed)
        const bool cropped = crop && crop[2] > 0 && crop[3] > 0;
        menu_note_present_sizes(cropped ? (uint32_t)crop[2] : sw, cropped ? (uint32_t)crop[3] : sh, dev.swap_extent.width,
                                dev.swap_extent.height);
    }
    menu_tick();
    Frame& f = frames[frame_index];
    const int log_slot = frame_index;
    frame_index = (frame_index + 1) % 3;
    if (gpu_timed("a frame slot's fence", [&] { return vkWaitForFences(dev.device, 1, &f.done, VK_TRUE, UINT64_MAX); }) == VK_ERROR_DEVICE_LOST) device_lost();
    framelog_collect(log_slot);
    uint32_t index = 0;
    // ((Triforce) RX_VK_ACQUIRE_FENCE: an image held from a swapchain made again since is let go; one still held is looked at
    // again instead of acquiring another, and a new acquire signals the fence, not the semaphore, unless the switch is off or
    // DLSS frame generation runs)
    if (held_image.on && held_image.generation != dev.swap_generation) held_image_drop();
    bool fenced = held_image.on;
    VkResult res = VK_SUCCESS;
    if (held_image.on) {
        index = held_image.index;
    } else {
#ifdef _WIN32
        const uint64_t acquire_timeout = UINT64_MAX;
#else
        // (linux: a Wayland compositor gives no image back while the window cannot be seen: its screen asleep, another workspace. A
        // wait without end there held the presentation thread, and with it the game, until the screen came back. 100 ms, then the
        // window is taken as not shown: frames are not waited for and not shown, and the game goes on at its speed, as on Windows,
        // until an image comes back)
        static bool unseen = false;
        const uint64_t acquire_timeout = unseen ? 0 : 100000000ull;
#endif
        const VkFence fence = acquire_fence_on() && !dlssg::active() ? acquire_fence() : VK_NULL_HANDLE;
        fenced = fence != VK_NULL_HANDLE;
        res = gpu_timed("vkAcquireNextImageKHR", [&] { return vkAcquireNextImageKHR(dev.device, dev.swapchain, acquire_timeout, fenced ? VK_NULL_HANDLE : f.acquired, fence, &index); });
        if (res == VK_ERROR_DEVICE_LOST) device_lost();
#ifndef _WIN32
        if (res == VK_TIMEOUT || res == VK_NOT_READY) {
            if (!unseen) logf("vk: the window is not shown (no image back in 100 ms): frames are not shown until it is");
            unseen = true;
            return;
        }
        if (unseen && (res == VK_SUCCESS || res == VK_SUBOPTIMAL_KHR)) {
            unseen = false;
            logf("vk: the window is shown again");
        }
#endif
        // ((Triforce, 11-22, the performance audit's PRESENT-45, after Source A's) the window's surface lost at the acquire
        // (RX_VK_SURFACE_RECOVER: vk_main.cpp surface_recover): no image was given. What hangs on the surface is let go (the
        // present before is out: present_thread_settle above), and the next present makes them again, as after a resize; this
        // result was not handled before, so every later acquire failed and the picture stayed as it was)
        if (surface_recover(res)) {
            std::lock_guard qk(dev.present_mu);
            invalidate_lost_surface();
            uint64_t none = 0;
            dev.swap_resize.compare_exchange_strong(none, (uint64_t)dev.swap_extent.width << 32 | dev.swap_extent.height,
                                                    std::memory_order_release, std::memory_order_relaxed);
            return;
        }
        if (res == VK_ERROR_OUT_OF_DATE_KHR) {
            std::lock_guard qk(dev.present_mu);
            create_swapchain(dev.swap_extent.width, dev.swap_extent.height);
            return;
        }
        if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR) return;
        present_check_acquired(index, dev.swap_generation);   // ((Triforce) RX_VK_PRESENT_CHECK)
    }
    if (fenced) {   // ((Triforce) RX_VK_ACQUIRE_FENCE: the image free before anything is recorded for it; the wait is the pacing's)
        const auto w0 = std::chrono::steady_clock::now();
        // ((Triforce, 11-23) acquired ahead and waited free on the present thread: its fence reset already, nothing to wait for)
        const VkResult ready = held_image.on && held_image.free ? VK_SUCCESS : image_free(held_image.on ? 0 : 250000000ull);
        if (ready == VK_ERROR_DEVICE_LOST) device_lost();
        present_fig.paced_ns.fetch_add(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - w0).count(),
            std::memory_order_relaxed);
        if (ready != VK_SUCCESS) {   // (not free: held, this frame not shown)
            if (!held_image.on) {
                held_image = {true, index, dev.swap_generation, 0, held_logged < 16};
                if (held_image.logged) {
                    held_logged++;
                    logf("vk: swapchain image %u not free 250 ms after its acquire (the window covered?): held, frames not "
                         "shown until it is (RX_VK_ACQUIRE_FENCE)", index);
                }
            }
            held_image.presents++;
            // (never given back: a new swapchain, as F11 makes (held_remake_due). The present before this one is out
            // (present_thread_settle above) and the present thread idle; the queue's lock as the out-of-date path's above.
            // The held image and its fence are let go at the next present, by the generation)
            const int64_t now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            if (!held_image.since_ns) held_image.since_ns = now_ns;
            if (held_remake_due(now_ns - held_image.since_ns, held_remakes)) {
                if (held_remakes_said < 16)
                    held_remakes_said++, logf("vk: swapchain image %u not free %.0f s after its acquire: the swapchain made again",
                                              index, (now_ns - held_image.since_ns) / 1e9);
                if (held_remakes < 1000) held_remakes++;
                std::lock_guard qk(dev.present_mu);
                // ((Triforce) the old swapchain, its image held, let go first and never passed as oldSwapchain: AMD's Windows
                // driver (26.11.2) given it did not return from vkCreateSwapchainKHR for 20 s, or ever, the queue's lock held
                // all that time, the recorder and the game stopped with it. vk_main.cpp retire_swapchain)
                const uint32_t width = dev.swap_extent.width, height = dev.swap_extent.height;
                retire_swapchain();
                create_swapchain(width, height);   // (not made, a window with no size: the chain is gone, made again by a present as after a resize)
                held_image.since_ns = now_ns;   // (not made, a window with no size: tried again only after the next wait, not at each present)
            }
            return;
        }
        if (held_image.on && held_image.logged)
            logf("vk: swapchain image %u free again after %d presents not shown", index, held_image.presents);
        held_image = {};
        held_remakes = 0;
    }
    if (vkResetFences(dev.device, 1, &f.done) == VK_ERROR_DEVICE_LOST) device_lost();
    if (vkResetCommandPool(dev.device, f.pool, 0) == VK_ERROR_DEVICE_LOST) device_lost();
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(f.cmd, &bi) == VK_ERROR_DEVICE_LOST) device_lost();
    VkImage dst = dev.swap_images[index];
    full_barrier(f.cmd);   // (after the game's work for the frame: earlier submits on this queue)
    // ((Triforce) RX_VK_CHECKPOINTS: the present's blit has markers: begun (after the image's acquire, which its submit waits for
    // unless the image was waited for on the CPU, RX_VK_ACQUIRE_FENCE),
    // the menu, and its end. The owner's device losses stopped between two frames, where the present had none: checkpoint_kinds.h)
    checkpoint_mark(f.cmd, index, 'p');
    image_barrier(f.cmd, dst, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    const PresentAspect aspect{src && host && host->aspect_ratio ? host->aspect_ratio() : 0.0f};
    const PresentRect rect = present_rect(sw, sh, crop, dev.swap_extent.width, dev.swap_extent.height, aspect);
    [[maybe_unused]] uint32_t trace_route = 0; // direct; 1 scaled, 2 clear, 3 HDR conversion
    const bool has_bars = rect.x || rect.y || rect.w != dev.swap_extent.width || rect.h != dev.swap_extent.height;
    if (has_bars) {
        const VkClearColorValue black{0.0f, 0.0f, 0.0f, 1.0f};
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(f.cmd, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
        // The following blit overlaps the clear in the content rectangle.
        image_barrier(f.cmd, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    }
    // ((Triforce, 11-22, N64 Classic) where the picture goes, for its TV's screen: the options drawn under it, the mouse after it)
    n64_screen_begin(rect.x, rect.y, rect.w, rect.h, dev.swap_extent.width, dev.swap_extent.height);
    const VkImage scaled = src && view ? framegen_scale(f.cmd, view, src, sw, sh, crop, rect.w, rect.h) : VK_NULL_HANDLE;
    n64_screen_end();
    // (hookshot) the Insert menu's HDR: the picture (scaled, or the game's own with its crop) to HDR10, copied in as the SDR one is
    // (lab, 11-13) RX_VK_TEST_HDR_PASS=1: the HDR pass on a screen that is not HDR (its colours are wrong there, by design):
    // whether the pass gets a picture at all can be seen without an HDR display
    static const bool test_hdr = getenv("RX_VK_TEST_HDR_PASS") != nullptr;
    const VkImage hdr_image = (dev.hdr || test_hdr) && src && view && !present_native_pq.load(std::memory_order_relaxed)
        ? (scaled ? framegen_hdr(f.cmd, framegen_scaled_view(), rect.w, rect.h, nullptr, rect.w, rect.h)
                  : framegen_hdr(f.cmd, view, sw, sh, crop, rect.w, rect.h))
        : VK_NULL_HANDLE;
    if (hdr_image) {
        trace_route = 3;
        full_barrier(f.cmd);
        blit_crop_to_rect(f.cmd, hdr_image, rect.w, rect.h, nullptr, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, rect);
    } else if (scaled) {
        trace_route = 1;
        blit_crop_to_rect(f.cmd, scaled, rect.w, rect.h, nullptr, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, rect);
    } else if (src) {
        blit_crop_to_rect(f.cmd, src, sw, sh, crop, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, rect);
    } else {
        trace_route = 2;
        const VkClearColorValue black{};
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(f.cmd, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
    }
    // ((Triforce) RX_VK_FRAMELOG_WINDOW=1, with the frame log: the window's own image is copied instead, after everything drawn
    // into it (the scaling, the sharpening, HDR, the menu), right before it goes to the present: what the present shows, not the
    // picture the blit read. Where the swapchain's images cannot be read (no transfer source, no blit from their format): the
    // picture, as without it)
    const bool log_window = src && framelog_on() && framelog_window_ok();
    if (src && framelog_on() && !log_window && !(framelog_xr_on() && vk_xr_active())) {
        static uint32_t seq;
        LogSlot& l = log_slots[log_slot];
        image_barrier(f.cmd, log_image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        // ((Triforce, 12-04, lab) RX_VK_FRAMELOG_REGION=x,y,w,h: that part of the game's picture (its pixels) logged at 320x180 instead
        // of the whole: thin things (ivy, grass) at their own detail, where the whole picture's 8x8 pixels a cell hid their flicker.
        // The Market's ivy at 0,0,320,180 (1:1): plan1126lackevents.py told the black foliage from clean (114 against 0 a 1000)
        static int reg[4] = {0, 0, 0, 0};
        static const bool reg_on = [] {
            const char* e = getenv("RX_VK_FRAMELOG_REGION");
            const bool ok = e && sscanf(e, "%d,%d,%d,%d", &reg[0], &reg[1], &reg[2], &reg[3]) == 4 && reg[0] >= 0 && reg[1] >= 0 && reg[2] > 0 && reg[3] > 0;
            if (e) logf("vk: frame log: %s (RX_VK_FRAMELOG_REGION=%s)", ok ? "a region of the picture" : "region not understood, the whole picture", e);
            return ok;
        }();
        int log_crop[4];
        if (reg_on) {
            log_crop[0] = (crop && crop[2] > 0 ? crop[0] : 0) + reg[0], log_crop[1] = (crop && crop[3] > 0 ? crop[1] : 0) + reg[1];
            log_crop[2] = reg[2], log_crop[3] = reg[3];
        }
        blit_crop(f.cmd, src, sw, sh, reg_on ? log_crop : crop, log_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kLogW, kLogH);
        image_barrier(f.cmd, log_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        const VkBufferImageCopy c{0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {kLogW, kLogH, 1}};
        vkCmdCopyImageToBuffer(f.cmd, log_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, l.buf, 1, &c);
        capture_host_read_barrier(f.cmd, l.buf, (VkDeviceSize)kLogW * kLogH * 4);
        l.used = true, l.at = host->now_ns(), l.seq = seq++, l.kind = present_kind.load();
    }
    // ((Triforce) NVIDIA DLSS frame generation through Streamline: the picture from before the HUD, taken into the swapchain
    // image's form as the picture just was (vk_framegen.cpp framegen_hudless_for_dlssg), as its HUD-less colour, so the frames
    // it makes leave the hearts, the minimap and the prompts where they are; none (the tag removed) on a present without it
    // (a held picture, the start-up screen, a menu, a movie). Before the overlays below, which are not the game's picture
    // either: DLSS-G keeps them in place too. RX_VK_DLSSG_HUDLESS=0: the swapchain image alone, as before
    if (dlssg::active() && dlssg::hudless_wanted()) {
        const bool dlssg_game_picture = present_dlssg_picture;   // (do_present's game frame: it clears the mark after)
        VkImage hudless = VK_NULL_HANDLE;
        VkImageView hudless_view = VK_NULL_HANDLE;
        if (!dlssg_game_picture || !src || !view ||
            !framegen_hudless_for_dlssg(f.cmd, view, sw, sh, crop, rect.x, rect.y, rect.w, rect.h, dev.swap_extent.width,
                                        dev.swap_extent.height, dev.swap_format, hdr_image != VK_NULL_HANDLE, &hudless,
                                        &hudless_view))
            hudless = VK_NULL_HANDLE, hudless_view = VK_NULL_HANDLE;
        dlssg::hudless(f.cmd, hudless, hudless_view, dev.swap_format, dev.swap_extent.width, dev.swap_extent.height);
    }
    // Geometry trace: after choosing the actual presentation route, without frame-log pixel readback.
    static const bool trace_geometry = getenv("RX_VK_PRESENT_LOG") && atoi(getenv("RX_VK_PRESENT_LOG")) != 0;
    if (trace_geometry) {
        static PresentGeometryTrace trace;
        PresentGeometrySample sample;
        const PresentContentSize content = present_content_size(sw, sh, crop);
        sample.source = {sw, sh};
        sample.content = {content.w, content.h};
        sample.output = {dev.swap_extent.width, dev.swap_extent.height};
        sample.destination = {rect.x, rect.y, rect.w, rect.h};
        sample.crop_supplied = crop != nullptr;
        if (crop) std::copy_n(crop, 4, sample.crop.begin());
        sample.sampled_view = view != VK_NULL_HANDLE;
        sample.host_aspect(src && host && host->aspect_ratio, aspect.ratio);
        sample.kind = src ? std::min(present_kind.load(), 1u) : 2;
        sample.route = trace_route;
        sample.filter = opts.upscale;
        sample.sharpness = opts.sharpness;
        sample.framegen = framegen_row_now();   // ((Triforce) 12-02: the row in effect, NVIDIA DLSS's too)
        const PresentTraceDecision decision = trace.note(sample);
        if (decision == PresentTraceDecision::Emit) {
            const char* kinds[] = {"game", "made", "startup"};
            const char* routes[] = {"direct", "scaled", "clear", "hdr"};
            const char* aspects[] = {"unavailable", "invalid", "valid"};
            logf("vk: present geometry: kind=%s source=%ux%u crop=%s:%d,%d %dx%d content=%ux%u output=%ux%u "
                 "destination=%u,%u %ux%u host-aspect=%s:%.9g route=%s view=%d filter-request=%d sharpness-request=%d framegen-request=%d",
                 kinds[sample.kind], sw, sh, crop ? "supplied" : "none", sample.crop[0], sample.crop[1], sample.crop[2], sample.crop[3],
                 content.w, content.h, sample.output[0], sample.output[1], rect.x, rect.y, rect.w, rect.h,
                 aspects[sample.aspect_state], sample.aspect, routes[sample.route], int(sample.sampled_view), sample.filter,
                 sample.sharpness, sample.framegen);
        } else if (decision == PresentTraceDecision::Limit) {
            logf("vk: present geometry: limit of %u changes reached; further geometry messages suppressed", PresentGeometryTrace::kLimit);
        }
    }
    if (src) {   // ((Triforce) Flatscreen 3D: the game's picture made in 3D, before the menu is drawn over it (vk_xr.cpp)
        const PresentSourceRect fr = present_source_rect(sw, sh, crop);
        const int pic[4] = {(int)fr.x, (int)fr.y, (int)fr.w, (int)fr.h}, to[4] = {(int)rect.x, (int)rect.y, (int)rect.w, (int)rect.h};
        vk_xr_flat3d(f.cmd, dst, dev.hdr || hdr_image, pic, to);
    }
    checkpoint_mark(f.cmd, index, 'M');   // ((Triforce) RX_VK_CHECKPOINTS)
    menu_record(f.cmd, index, dev.swap_extent.width, dev.swap_extent.height);   // (hookshot) Dear ImGui's overlays, over all of it
    if (log_window) {   // ((Triforce) RX_VK_FRAMELOG_WINDOW: the window's image as it goes to the present, above)
        static uint32_t wseq;
        LogSlot& l = log_slots[log_slot];
        image_barrier(f.cmd, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);   // (blit_crop reads GENERAL)
        image_barrier(f.cmd, log_image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        blit_crop(f.cmd, dst, dev.swap_extent.width, dev.swap_extent.height, nullptr, log_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  kLogW, kLogH);
        image_barrier(f.cmd, log_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        const VkBufferImageCopy c{0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {kLogW, kLogH, 1}};
        vkCmdCopyImageToBuffer(f.cmd, log_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, l.buf, 1, &c);
        capture_host_read_barrier(f.cmd, l.buf, (VkDeviceSize)kLogW * kLogH * 4);
        l.used = true, l.at = host->now_ns(), l.seq = wseq++, l.kind = present_kind.load();
        image_barrier(f.cmd, dst, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    }
    // ((Triforce VR) the window's image, the menu over the game, copied for the headset (vk_xr.cpp); this submit signals it. The
    // game's own picture with it, where the head's view drew it: its place in src)
    VkSemaphoreSubmitInfo xr_sig{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    VkImageLayout dst_layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    if (dev.swap_readable && vk_xr_wants_capture(dev.hdr || hdr_image)) {
        image_barrier(f.cmd, dst, dst_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        dst_layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        const PresentSourceRect pr = present_source_rect(sw, sh, crop);
        const int pic[4] = {(int)pr.x, (int)pr.y, src ? (int)pr.w : 0, src ? (int)pr.h : 0};
        framelog_xr_slot = log_slot;   // ((Triforce VR) RX_VK_FRAMELOG_XR: the headset's picture into this present's slot)
        vk_xr_capture(f.cmd, dst, dev.swap_extent, dev.swap_format, src, VK_IMAGE_LAYOUT_GENERAL, pic, &xr_sig);
        framelog_xr_slot = -1;
    }
    image_barrier(f.cmd, dst, dst_layout, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    dlssg::frame(f.cmd, dev.swap_extent.width, dev.swap_extent.height);   // (Triforce: this frame's camera, depth and motion for Streamline)
    checkpoint_mark(f.cmd, index, 'P');   // ((Triforce) RX_VK_CHECKPOINTS)
    if (vkEndCommandBuffer(f.cmd) == VK_ERROR_DEVICE_LOST) device_lost();
    // after the image's acquisition. (Not on the timeline: one queue runs submits in order, and a wait for a value
    // another thread had counted but not yet submitted blocked the queue for good). ((Triforce) RX_VK_ACQUIRE_FENCE: none when
    // the image was waited for on the CPU: it is free already)
    VkSemaphoreSubmitInfo waits[1] = {{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO}};
    waits[0].semaphore = f.acquired;
    waits[0].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkSemaphoreSubmitInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    signal.semaphore = dev.swap_rendered[index];
    signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkCommandBufferSubmitInfo cb{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    cb.commandBuffer = f.cmd;
    VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    si.waitSemaphoreInfoCount = fenced ? 0 : 1;
    si.pWaitSemaphoreInfos = fenced ? nullptr : waits;
    si.commandBufferInfoCount = 1;
    si.pCommandBufferInfos = &cb;
    si.signalSemaphoreInfoCount = 1;
    si.pSignalSemaphoreInfos = &signal;
    const VkSemaphoreSubmitInfo signals[2] = {signal, xr_sig};
    if (xr_sig.semaphore) si.signalSemaphoreInfoCount = 2, si.pSignalSemaphoreInfos = signals;
    std::unique_lock qk(dev.present_mu);
    if (!pend.cbs.empty()) flush_reason = FR_PRESENT;
    queue_flush_locked();
    static int64_t presents_counted, st_flushes0, st_cbs0, r0[FR_COUNT];
    if (st_flushes && ++presents_counted % 120 == 0) {
        logf("vk: batched submits: %lld flushes, %.1f command buffers each, over 120 presents; by reason: poll %lld, wait %lld, "
             "slot %lld, present %lld, cap %lld, value %lld, idle %lld, other %lld; %lld looks with nothing held, without the queue's "
             "lock (RX_VK_PEND_HELD)", (long long)(st_flushes - st_flushes0),
             (double)(st_batched_cbs - st_cbs0) / std::max<int64_t>(1, st_flushes - st_flushes0),
             (long long)(st_reason[FR_POLL] - r0[FR_POLL]), (long long)(st_reason[FR_WAIT] - r0[FR_WAIT]),
             (long long)(st_reason[FR_SLOT] - r0[FR_SLOT]), (long long)(st_reason[FR_PRESENT] - r0[FR_PRESENT]),
             (long long)(st_reason[FR_CAP] - r0[FR_CAP]), (long long)(st_reason[FR_VALUE] - r0[FR_VALUE]),
             (long long)(st_reason[FR_IDLE] - r0[FR_IDLE]),   // ((Triforce, 11-22, SYNC-09) RX_VK_BATCH_IDLE's
             (long long)(st_reason[FR_OTHER] - r0[FR_OTHER]), (long long)st_flush_lockfree.exchange(0, std::memory_order_relaxed));
        st_flushes0 = st_flushes, st_cbs0 = st_batched_cbs;
        std::memcpy(r0, st_reason, sizeof r0);
    }
    reflex_submit_ends();
    dlssg::submit_end();
    // (Triforce: where the blit goes among the timeline's values, for the stall line's waits behind a present)
    stall_ct.blit_after[stall_ct.blits.fetch_add(1, std::memory_order_relaxed) % 8].store(stall_ct.queue_top.load(std::memory_order_relaxed),
                                                                                        std::memory_order_relaxed);
    // ((Triforce) RX_VK_PRESENT_CHECK: this blit numbered, for its present to name)
    const uint64_t check_ticket = present_check_blit(index, dev.swap_generation, blocked_n.load(std::memory_order_relaxed) > 0);
    res = vkQueueSubmit2(dev.queue, 1, &si, f.done);
    if (res == VK_ERROR_DEVICE_LOST) device_lost();
    if (res != VK_SUCCESS) res = submit_again(res, si, f.done);   // (refused for want of memory: made again, submit_retry.h)
    if (res == VK_SUCCESS) vk_xr_captured(&xr_sig);   // ((Triforce VR) the copy is the newest for the headset)
    // ((Triforce) RX_VK_PRESENT_THREAD: a picture of the game's goes on from here on the present thread (present_thread.h), its
    // blit on the queue as before; this thread goes on to its next frame. Otherwise the rest here, as before)
    const PresentOut out{index, smooth_mine, check_ticket, present_check_frame, dev.swap_generation, f.done, antilag_frame()};
    if (present_thread_wanted()) {
        qk.unlock();
        return present_thread_hand(out);
    }
    present_out(out, qk, false);
}

/// (Triforce) A present's last step, its blit on the queue: the pacing's wait for an early picture, the present with its
/// markers, the frame log. On the presenting thread with the queue's lock (qk) held (on_thread false), or on the present
/// thread with it not taken: there a swapchain out of date or suboptimal is made again by the next present_image, as after
/// a resize (it waits for this one first)
static void present_out(const PresentOut& o, std::unique_lock<QueueMutex>& qk, bool on_thread) {
    uint32_t index = o.index;
    VkResult res = VK_SUCCESS;
    // ((Triforce) Threaded rendering's held present: on the present thread, the blit done before the present is asked for)
    if (on_thread && present_hold_on() && !present_hold_for_blit(o.done)) {
        present_out_res = VK_NOT_READY;
        return;
    }
    const auto t0 = std::chrono::steady_clock::now();
    smooth_present(qk);   // ((Triforce) RX_VK_PACE_SMOOTH: an early picture of the game's waits here, its blit on the queue)
    const auto t1 = std::chrono::steady_clock::now();
    if (vk_ft_on()) vk_ft("pace waited %.3f ms", std::chrono::duration<double, std::milli>(t1 - t0).count());
    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.pNext = reflex_present_id(nullptr);   // (NVIDIA Reflex: the frame's present id, and its present's markers)
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &dev.swap_rendered[index];
    pi.swapchainCount = 1;
    pi.pSwapchains = &dev.swapchain;
    pi.pImageIndices = &index;
    antilag_present();   // (AMD Anti-Lag 2: the frame's present stage)
    dlssg::present_marker(false);   // (Triforce, DLSS frame generation: the present goes through Streamline's interposer below)
    // (hookshot) vkQueuePresentKHR blocked a quarter of the display thread's time with frame interpolation at 4x (a 14700K and an
    // RTX 5070 Ti), and with the queue's lock held there the game's main thread waited ~9% of its time and the presentation thread
    // ~15% to submit. With a queue of their own (dev.present_queue, a compute family's: vk_main.cpp create_device) the presents go
    // out with the submits' lock let go: the blit (present_image) signals swap_rendered on the replay's queue (submitted already, as a binary
    // semaphore's wait needs). (Waiting for the blit's fence before the present, with the lock let go, was worse.)
    // ((Triforce) the lock may be let go already: smooth_present waited without it)
    const auto ft_qp0 = std::chrono::steady_clock::now();
    present_check_present(index, o.gen, o.blit, o.frame, o.done);   // ((Triforce) RX_VK_PRESENT_CHECK)
    if (dev.present_queue) {
        if (qk.owns_lock()) qk.unlock();
        std::lock_guard pq(dev.present_queue_mu);
        res = gpu_timed("vkQueuePresentKHR", [&] { return vkQueuePresentKHR(dev.present_queue, &pi); });
    } else {
        if (!qk.owns_lock()) qk.lock();
        res = gpu_timed("vkQueuePresentKHR", [&] { return vkQueuePresentKHR(dev.queue, &pi); });
    }
    if (on_thread) present_out_res = res;   // ((Triforce) the present thread's acquire ahead: after a present made as it is)
    if (vk_ft_on()) vk_ft("qpresent %.3f ms", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ft_qp0).count());
    if (res == VK_ERROR_DEVICE_LOST) device_lost();
    {   // ((Triforce) the present's 120-present line: present_thread_line)
        const auto t2 = std::chrono::steady_clock::now();
        const int64_t call = std::chrono::duration_cast<std::chrono::nanoseconds>(t2 - t1).count();
        present_fig.outs.fetch_add(1, std::memory_order_relaxed);
        present_fig.paced_ns.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count(), std::memory_order_relaxed);
        present_fig.call_ns.fetch_add(call, std::memory_order_relaxed);
        fig_max(present_fig.call_max_ns, call);
    }
    dlssg::present_marker(true);
    pace::presented();   // (Triforce: a present went out, for the limiters beside the game's own wait: vk_pace.cpp)
    reflex_presented();
    if (res < 0 && res != VK_ERROR_OUT_OF_DATE_KHR) {   // (a present that failed: said, a few times)
        static int logged;
        if (logged++ < 8) logf("vk: present failed (VkResult %d%s)", (int)res, dev.present_queue ? ", on the presents' own queue" : "");
    }
    {   // (RX_VK_FRAME_LOG=<file>: one CSV line a present: frame, seconds since the first, frame time in ms. Frame
        // pacing on the Steam Deck, where MangoHud's log stays empty under gamescope)
        static FILE* fl = getenv("RX_VK_FRAME_LOG") ? std::fopen(getenv("RX_VK_FRAME_LOG"), "w") : nullptr;
        static std::chrono::steady_clock::time_point first, prev;
        static uint64_t frames;
        if (fl) {
            const auto t = std::chrono::steady_clock::now();
            if (!frames) first = prev = t, std::fputs("frame,time_s,frametime_ms\n", fl);
            std::fprintf(fl, "%llu,%.4f,%.3f\n", (unsigned long long)frames, std::chrono::duration<double>(t - first).count(),
                         std::chrono::duration<double, std::milli>(t - prev).count());
            prev = t;
            if (++frames % 60 == 0) std::fflush(fl);
        }
    }
    // ((Triforce, 11-22, the performance audit's PRESENT-45, after Source A's) the window's surface lost at the present:
    // let go here on the presenting thread; on the present thread only noted, for the next present_image (it waits for
    // this present first, and it alone makes and lets go of the swapchain)
    if (surface_recover(res)) {
        if (on_thread) {
            surface_lost_noted.store(true, std::memory_order_release);
            return;
        }
        if (!qk.owns_lock()) qk.lock();
        invalidate_lost_surface();
        return;
    }
    if (res == VK_ERROR_OUT_OF_DATE_KHR || res == VK_SUBOPTIMAL_KHR) {
        if (on_thread) {   // ((Triforce) as a resize: unless a newer one is noted already, which the next present takes)
            uint64_t none = 0;
            dev.swap_resize.compare_exchange_strong(none, (uint64_t)dev.swap_extent.width << 32 | dev.swap_extent.height,
                                                    std::memory_order_release, std::memory_order_relaxed);
            return;
        }
        if (!qk.owns_lock()) qk.lock();
        create_swapchain(dev.swap_extent.width, dev.swap_extent.height);
    }
}


namespace {

void set_texture_pool_size(int) {}
void read_texels(const nvn_tex* t, unsigned level, unsigned layer0, const NVNcopyRegion* r, uint8_t* dst, uint64_t row,
                 uint64_t img) {
    finish();   // (what the submits before it wrote)
    std::lock_guard lk(replay_mu);
    {   // (RX_VK_LOG_READ_TEXELS=1: the CPU reading textures back, 200 lines: are they ones the GPU wrote?)
        static const bool log_reads = getenv("RX_VK_LOG_READ_TEXELS") != nullptr;
        static int logged;
        if (log_reads && t && logged < 200) {
            logged++;
            Texture* tex = texture_get(t, false);
            logf("vk: ReadTexels %#llx %ux%ux%u NVN %#x level %u layer %u region (%d,%d,%d %dx%dx%d) row %llu: %s", (unsigned long long)t->gpu,
                 t->d.width, t->d.height, t->d.depth, t->d.format, level, layer0, r ? r->xoffset : 0, r ? r->yoffset : 0,
                 r ? r->zoffset : 0, r ? r->width : 0, r ? r->height : 0, r ? r->depth : 0, (unsigned long long)row,
                 !tex ? "no image" : tex->gpu_written ? (tex->released ? "rendered, finalized" : "RENDERED (guest memory is stale)")
                                                     : "uploaded");
        }
    }
    texture_read_texels(t, level, layer0, r, dst, row, img, false);
}
/// (host: virtual pages [gpu, gpu + size) are about to be unmapped or remapped) what the GPU wrote into textures there
/// goes into their memory first, as on the console, where it is there all along (vk_texture.cpp, texture_flush_to_guest)
bool replay_behind();
void vmap_changing(uint64_t gpu, uint64_t size) {
    if (!size) return;
    static const bool log_calls = getenv("RX_VK_LOG_VMAP_CHANGING") != nullptr;   // (each call, 300 lines)
    static std::atomic<int> logged{0};
    // (the list of GPU-written textures is complete only once the replay has caught up: MK World unmaps a tile's pool
    // a frame or two after it submitted the drawing, which the replay may not have recorded yet)
    const bool listed = texture_gpu_written_in(gpu, size);
    bool behind = false, listed_after = listed;
    if (!listed) {
        behind = replay_behind();
        if (behind) {
            wait_queue_empty();
            listed_after = texture_gpu_written_in(gpu, size);
        }
    }
    if (log_calls && logged++ < 300)
        logf("vk: vmap changing %#llx..%#llx: listed %d, replay behind %d, listed after %d", (unsigned long long)gpu,
             (unsigned long long)(gpu + size), (int)listed, (int)behind, (int)listed_after);
    if (!listed_after) return;
    wait_queue_empty();   // (the work the game recorded before: submitted)
    std::lock_guard lk(replay_mu);
    const int n = texture_flush_to_guest(gpu, size);
    if (log_calls && logged < 300) logf("vk: vmap changing %#llx: %d written back", (unsigned long long)gpu, n);
}
void write_texels(const nvn_tex* t, unsigned level, unsigned layer0, const NVNcopyRegion* r, const uint8_t* src,
                  uint64_t row, uint64_t img) {
    // ((Triforce, 12-08) a stuck start's two loading threads sat in this call in every dump (WriteTexels, lr 0x809e9e58) with the
    // replay thread on: a call of 50 ms or more says where its time went (the replay's queue emptied, the GPU's wait, the replay's
    // lock, the copy), 40 lines at most)
    using clk = std::chrono::steady_clock;
    const auto t0 = clk::now();
    wait_queue_empty();   // (after the submits before it read the texture: finish(), its two waits timed apart)
    const auto t1 = clk::now();
    wait_value(pushed.load());
    const auto t2 = clk::now();
    std::lock_guard lk(replay_mu);
    const auto t3 = clk::now();
    texture_read_texels(t, level, layer0, r, const_cast<uint8_t*>(src), row, img, true);
    const auto t4 = clk::now();
    static std::atomic<int64_t> calls{0}, told{0};
    const int64_t n = ++calls;
    const auto ms = [](clk::duration d) { return std::chrono::duration<double, std::milli>(d).count(); };
    if (ms(t4 - t0) >= 50.0 && told.fetch_add(1) < 40)
        logf("vk: WriteTexels #%lld took %.1f ms: the replay's queue emptied %.1f, the GPU's wait %.1f, the replay's lock %.1f, the "
             "copy %.1f (%ux%u level %u; the replay thread %s)", (long long)n, ms(t4 - t0), ms(t1 - t0), ms(t2 - t1), ms(t3 - t2),
             ms(t4 - t3), t ? t->d.width : 0, t ? t->d.height : 0, level, async_on() ? "on" : "off");
}
void stats(int64_t* draws, int64_t* skipped, int64_t* pipelines) {
    int64_t v[4] = {0, 0, 0, 0};
    draw_stats(&v[0], &v[1], &v[2], &v[3]);
    if (draws) *draws = v[0];
    if (skipped) *skipped = v[1];
    if (pipelines) *pipelines = v[3];
}
void register_texture_locked(int id, const nvn_tex* t, const nvn_view* v) {
    register_texture(id, t, v);
    texture_warm_note(id);   // ((Triforce) tex_warm.h)
}
void do_program_released(const nvn_prog* p) {
    std::lock_guard lk(replay_mu);   // (the replay may be translating it)
    // ((Triforce) and once no program pick has the shaders' lock let go for a read (vk_shader.cpp, program_read_once.h): the
    // pick holds its program's stage codes, which the release lets go)
    program_released_after_reads(p);
}

// ---- the replay thread (RX_VK_ASYNC=0: none) ----
// The game's submits and presents are queued and replayed by a thread of the back end's own, so the game's thread
// (MKW's Presentation Thread, 70% busy replaying before) goes on with its frame while the last one is recorded. As on
// the console, where the GPU reads the commands and the memory they name after the submit: the host resolves the
// deferred bindings at the submit and keeps the recordings until rx_nvn_replayed() passes them (nvn_native.c), and
// a fence value is handed out at the submit, signalled when the replay's submission completes. At most two presents
// wait: the game is held at that when the replay falls behind. Finalized textures and programs are queued too, in
// order with the work that may still use them.
enum JobKind { JOB_SUBMIT, JOB_PRESENT, JOB_TEXTURE_RELEASED, JOB_PROGRAM_RELEASED, JOB_REGISTER_TEXTURE, JOB_REGISTER_SAMPLER,
               JOB_EVENT_SIGNAL };
struct Job {
    JobKind kind;
    std::vector<uint64_t> handles;
    nvn_tex tex;
    bool has_tex = false;
    int id = 0;                 // (a registration's slot, its view and sampler)
    nvn_view view{};
    bool has_view = false;
    nvn_samp_par samp{};
    uint64_t ev_gpu = 0;        // (a CPU signal: the event and its value)
    uint32_t ev_value = 0;
    bool ev_capture = false;    // (Triforce: a capture was taken at the signal, on the game's thread: event_signal_queued)
    uint64_t value = 0;         // (a submit's or present's timeline value: its fence, handed out as it came)
    uint64_t queue = 0;         // (a submit's queue)
    int crop[4] = {0, 0, 0, 0};
    bool has_crop = false;
    nvn_prog prog;
    std::vector<uint64_t> waits;   // ((Triforce) a submit: the events its command buffers wait for, when the host told them)
    bool waits_told = false;
    std::chrono::steady_clock::time_point queued;
    uint64_t seq = 0;              // ((Triforce, 12-08) its place among every job handed over: q_seq_in, wait_queue_empty)
};
std::mutex q_mu;
std::condition_variable q_cv, q_space, q_idle, q_done;
std::deque<Job> q_jobs;
std::atomic<int> q_count{0};   // ((Triforce) q_jobs' size, for the replay thread's look before it sleeps: no lock)
int q_presents = 0;
bool q_busy = false;
// ((Triforce, 12-08) the jobs handed over so far (each job's seq), the newest one taken off the queue, and the newest up to which
// every job has been run (set as a job taken from the main loop ends: what it took for itself inside, a present's, ended in it);
// all three q_mu's. wait_queue_empty waits for its own moment's jobs by them: see there)
uint64_t q_seq_in = 0, q_popped_max = 0, q_done_upto = 0;
std::unordered_map<uint64_t, uint64_t> q_last_async;   // (queue -> the value of its last submit handed over; q_mu)
// (Triforce, async_rules.h 1) The submissions handed over and not replayed whole yet, with the events they wait for: a signal of
// the CPU's takes its capture on the game's thread only when one of them may still wait for that event (event_signal_queued).
// RX_VK_ASYNC_EVENT_NOTES=0: at every signal with the thread behind, as before
async_rules::Notes wait_notes;                  // (q_mu)
std::atomic<int> wait_notes_n{0};               // (its size: nothing to take the lock for on the replay's side when 0)
std::atomic<int64_t> st_signals{0}, st_signal_captures{0}, st_signal_captures_left{0};
thread_local std::vector<uint64_t> tl_submit_waits;   // (the host's word for the submit this thread makes next: submit_waits)
thread_local bool tl_submit_waits_told = false;
bool wait_notes_on() {
    static const bool v = async_on() && async_rules::on_unless_zero(getenv("RX_VK_ASYNC_EVENT_NOTES"));
    return v;
}
/// (the host, by name: mkwvk_submit_waits) The events the submit this thread is about to make waits for; n 0: none
void submit_waits(const uint64_t* events, int n) {
    if (!wait_notes_on()) return;
    tl_submit_waits.assign(events, events + std::max(n, 0));
    tl_submit_waits_told = true;
}
/// The replay thread: the submission of that value is replayed whole (run_submit returned true for it)
void async_wait_done(uint64_t value) {
    if (!wait_notes_n.load(std::memory_order_acquire)) return;   // (always 0 with the replay on the submitting thread)
    std::lock_guard lk(q_mu);
    wait_notes.done(value);
    wait_notes_n.store((int)wait_notes.pending.size() + (wait_notes.over ? 1 : 0), std::memory_order_release);
}
/// (the host, by name: mkwvk_replay_idle_wait) Until the replay thread has nothing handed over left to record, or the time is up:
/// the game's present poll waits here without looking, while its frame is still being recorded (host/hos_thread.c present_poll).
/// True when the thread is idle (or there is none)
bool replay_idle_wait(uint64_t timeout_ns) {
    if (!async_on()) return true;
    std::unique_lock lk(q_mu);
    return q_done.wait_for(lk, std::chrono::nanoseconds(timeout_ns), [] { return q_jobs.empty() && !q_busy; });
}
// (Triforce, 11-14) The replay thread with nothing forced (the default with RX_VK_ASYNC=1; RX_VK_ASYNC_FORCED=1: as it was).
// The thread's mode was left behind when the submitting thread's replay got its ordering rules (sync_settle, the queues' own
// fences, readbacks waited for on the recordings' timeline): every catch-up of the game's threads (a readback, a virtual
// pool remapped, a finish) still made the stopped queues go past their event waits, ahead of the work they wait for, and
// held the caller until the replay thread had nothing left. At the Market with the game held one present ahead: 36.7 fps
// against 60 on the submitting thread, 522 of 3000 readbacks waiting 11.5 ms each, 60,000 waits gone past in a run where
// the submitting thread's replay has none, 52 cell blinks in 3,616 frames against 0. Now, as there: a catch-up waits for
// what was handed over to be replayed as far as its waits allow and forces nothing; a fence is its own queue's last submit,
// waited for on the recordings' timeline; a readback waits for the recording that writes its range back, not for the queue
bool async_unforced() {
    static const bool v = async_on() && !(getenv("RX_VK_ASYNC_FORCED") && atoi(getenv("RX_VK_ASYNC_FORCED")) != 0);
    return v;
}
uint64_t fence_q_async(uint64_t queue) {
    std::lock_guard lk(q_mu);
    auto it = q_last_async.find(queue);
    return it != q_last_async.end() ? it->second : q_values.load();
}
/// A wait for a value the replay thread has not recorded whole yet: until its next job ends (or half a millisecond). False
/// when the thread has nothing that could record it (idle, no queue stopped)
bool async_wait_step(uint64_t) {
    std::unique_lock lk(q_mu);
    if (q_jobs.empty() && !q_busy && !blocked_n.load()) return false;
    q_done.wait_for(lk, std::chrono::microseconds(500));
    return true;
}
int presents_ahead() {   // (RX_VK_PRESENTS_AHEAD=<n>: how many presents the game may hand over ahead of the replay)
    // (Triforce: one with nothing forced: OoT writes its double-buffered data again a frame after it handed it over, and a
    // replay two presents behind read the next frame's: the white and black frames the thread was turned off for)
    static const int n = std::clamp(getenv("RX_VK_PRESENTS_AHEAD") ? atoi(getenv("RX_VK_PRESENTS_AHEAD")) : async_unforced() ? 1 : 2, 1, 8);
    return n;
}

bool async_on() {
    // (hookshot: off by default. OoT rewrites double-buffered data right after a submit with no fence, which lands
    // inside a replay running behind (TotK Recomp's reason to replay on the submitting thread): whole-screen white or
    // black frames, 28 per 1000 gameplay frames, against 1.3 synchronous, at the same frame rate. RX_VK_ASYNC=1: on)
    // ((Triforce) unset: Threaded rendering's render thread (threaded_rendering.h, vk_main.cpp threaded_choice: Auto by default,
    // on from 4 physical cores; Off as before). The host asks the same answer (HOS_OPT_RENDER_THREAD: host/rx_backend.c rx_async_replay))
    static const bool on = getenv("RX_VK_ASYNC") ? atoi(getenv("RX_VK_ASYNC")) != 0 : threaded_render_thread();
    return on;
}

int64_t st_present_waits, st_present_waits_out;   // (Triforce-dev: presents that waited for their frame's signal; in vain)
int64_t st_present_wait_submits;   // ((Triforce VR, 12-17) submissions replayed while a present waited)
/// One job of the replay thread
void run_job(Job& j) {
    switch (j.kind) {
    case JOB_SUBMIT:
        lab_ab::delay("replay");   // (lab: the replay thread, once a frame)
        submit_job(j.handles, j.value, j.queue);
        break;
    case JOB_PRESENT:   // (the frame's work whole before it is shown)
        // (Triforce, 11-14) With the game a frame ahead of the replay, what is stopped at a present is mostly the NEXT
        // frame's work: the worker queues hand theirs over early, each waiting for the main queue's signal of that
        // frame, which comes after this present. Made to go here it ran ahead of its signaller: one present in ten at the
        // Market (1,499 of 15,000, 14,375 waits gone past) against 29 in a run of the submitting thread's replay. So a
        // present can let on what may go and force nothing (RX_VK_PRESENT_DRAIN=0); work that stays stopped then goes on
        // at its signal, or after hold_ms as anywhere. NOT the default: the first run with it stood at a loading screen
        // for good (the Market save, 5 draws a frame for six minutes, 11-14 03:20): a load waits for work only a present
        // makes go. The picture with the presents forcing showed no flicker (0 cell blinks in 6,472 frames)
        // (Triforce, async_rules.h 5) The stale way is the default with nothing forced: the forcing was 5,649 to 15,166 waits gone
        // past in a run of the thread against 0 on the submitting thread, each of them work that ran ahead of what it waits for.
        // RX_VK_PRESENT_DRAIN=1: every present forces, as it was; =0: none does
        if (static const async_rules::PresentDrain way = async_rules::present_drain(getenv("RX_VK_PRESENT_DRAIN"));
            async_unforced() && way == async_rules::PresentDrain::Keep) {
            burst_begin(0);
            schedule();
            burst_end();
        } else if (async_unforced() && way == async_rules::PresentDrain::Stale) {
            // (Triforce-dev) The present and the CPU's signal that lets the frame's stopped work on come from two of the
            // game's threads: one frame in 25 at the Market the present was handed over first (0.15 ms before the signal).
            // Shown at once it was the frame before again, and the next present had two frames' work before it (34 ms).
            // When nothing stopped has gone on since the last present, the jobs behind this one are done first, until
            // stopped work goes on or RX_VK_PRESENT_WAIT_MS (8) have passed
            static const int wait_ms = getenv("RX_VK_PRESENT_WAIT_MS") ? std::max(0, atoi(getenv("RX_VK_PRESENT_WAIT_MS"))) : 8;
            static int64_t resumed_at_present = -1;
            // ((Triforce VR) with a headset the wait does no submission (async_rules.h 5b): a later frame's scene replayed before this
            // present replaced VR's eye pictures and depth (kept one each) before the present took them: Accurate's flashing, its eyes
            // from two frames, the sideways jumps with Threaded rendering. Without any wait, as before 12-17, the window's image three
            // frames back was shown, and the headset's fallback to it jumped back. RX_VK_PRESENT_WAIT_VR)
            static const async_rules::PresentWaitVr wait_vr = async_rules::present_wait_vr(getenv("RX_VK_PRESENT_WAIT_VR"));
            const bool headset = vk_xr_active();
            if (wait_ms && blocked_n.load() && st_resumed == resumed_at_present && async_rules::present_waits(headset, wait_vr)) {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(wait_ms);
                st_present_waits++;
                while (blocked_n.load() && st_resumed == resumed_at_present) {
                    Job k;
                    {
                        std::unique_lock lk(q_mu);
                        if (!q_cv.wait_until(lk, deadline, [] { return !q_jobs.empty(); })) break;
                        if (!async_rules::present_wait_takes(q_jobs.front().kind == JOB_PRESENT, q_jobs.front().kind == JOB_SUBMIT, headset,
                                                             wait_vr))
                            break;
                        k = std::move(q_jobs.front()), q_jobs.pop_front();
                        q_popped_max = std::max(q_popped_max, k.seq);
                        q_count.fetch_sub(1, std::memory_order_release);
                    }
                    if (k.kind == JOB_SUBMIT) st_present_wait_submits++;
                    run_job(k);
                    update_blocked();
                }
                if (st_resumed == resumed_at_present) st_present_waits_out++;
            }
            drain_stale();
            resumed_at_present = st_resumed;
        } else {
            drain(0);
        }
        present_value = j.value;
        do_present(j.has_tex ? &j.tex : nullptr, j.has_crop ? j.crop : nullptr);
        break;
    case JOB_TEXTURE_RELEASED:   // (after the stopped work that may use it)
        // (Triforce: with nothing forced the release is kept until the stopped work has gone on, as on the submitting
        // thread's replay: update_blocked makes it then)
        if (async_unforced() && hold_releases() && blocked_n.load()) {
            std::lock_guard hl(held_mu);
            held_tex_releases.push_back(j.tex);
            st_held_releases++;
            break;
        }
        drain(1);
        do_texture_released(&j.tex);
        break;
    case JOB_PROGRAM_RELEASED:
        if (async_unforced() && hold_releases() && blocked_n.load()) {
            std::lock_guard hl(held_mu);
            held_prog_releases.push_back(j.prog);
            st_held_releases++;
            break;
        }
        drain(1);
        do_program_released(&j.prog);
        break;
    case JOB_REGISTER_TEXTURE:
        register_texture_copy(j.id, j.tex, j.has_view ? &j.view : nullptr);
        texture_warm_note(j.id);   // ((Triforce) tex_warm.h)
        break;
    case JOB_REGISTER_SAMPLER: register_sampler_copy(j.id, j.samp); break;
    case JOB_EVENT_SIGNAL:   // (the CPU set an event: the stopped ones may go on)
        ev_values[j.ev_gpu] = j.ev_value;
        if (j.ev_capture) {   // (the CPU's writes up to its signal, for what goes on from here: see event_signal_queued)
            std::lock_guard lk(replay_mu);
            uint64_t v = rec_value_now;
            for (const auto& [queue, q] : qruns)
                if (q.waiting) v = std::max(v, q.value);
            memory_take_capture(v, completed());
            st_resume_captures++;
        }
        burst_begin(0);
        schedule();
        burst_end();
        break;
    }
}

void replay_thread_main() {
    SetThreadDescription(GetCurrentThread(), L"mkw_vk replay");
    SetThreadPriority(GetCurrentThread(), replay_prio::own_thread(replay_prio_level()));   // ((Triforce) RX_VK_REPLAY_PRIO: replay_prio.h)
    // (on the core the host keeps free of the game's threads, hos_reserved_cpus: its last physical one)
    if (host->reserved_cpus) {
        if (const uint64_t m = host->reserved_cpus()) {
            // ((Triforce, 11-22, THREAD-09, replay_pin.h) where the cores are of more than one kind it may also run on the
            // other fastest ones, the reserved core its ideal processor: another program's thread there does not hold it up.
            // RX_VK_REPLAY_PIN_SOFT=0: the reserved core alone, as before)
            const uint64_t fast = replay_pin_soft(false), own = fast ? replay_pin_own() : 0;
            const uint64_t on = own ? replay_pin::wide(m, fast, own) : m;
            SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)on);
            if (on != m) replay_pin_set_ideal(replay_pin::ideal(m));
            logf("vk: the replay thread runs on logical processors %#llx, %#llx of them kept from the game's threads",
                 (unsigned long long)on, (unsigned long long)m);
        }
    }
    // ((Triforce) RX_VK_ASYNC_SPIN_US: the thread looks for its next job a moment before it sleeps (async_rules.h): a frame's
    // hand-overs come a fraction of a millisecond apart, and each wake of a sleeping thread was tens of microseconds of a frame
    // the game waits for)
    static const int64_t spin_ns = async_rules::spin_ns(getenv("RX_VK_ASYNC_SPIN_US"));
    for (;;) {
        Job j;
        bool have = false;
        if (spin_ns) {
            const auto t0 = std::chrono::steady_clock::now();
            while (!q_count.load(std::memory_order_acquire) && drain_waiters.load() <= 0 &&
                   std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count() < spin_ns)
                gate_wait::pause();
        }
        {
            std::unique_lock lk(q_mu);
            if (blocked_n.load())   // (a queue stopped at a wait: the next job, or on without it after a while)
                q_cv.wait_until(lk, blocked_since + std::chrono::milliseconds(hold_ms()),
                                [] { return !q_jobs.empty() || drain_waiters.load() > 0; });
            else
                q_cv.wait(lk, [] { return !q_jobs.empty(); });
            if (!q_jobs.empty()) j = std::move(q_jobs.front()), q_jobs.pop_front(), have = true, q_count.fetch_sub(1, std::memory_order_release);
            if (have) q_popped_max = std::max(q_popped_max, j.seq);
            q_busy = true;
        }
        if (blocked_n.load()) {   // (stopped ones: on now when another thread waits for the replay, or stopped too long)
            if (!have && drain_waiters.load() > 0) drain(2);   // (the jobs before its wait done)
            // ((Triforce) with a job in hand only after ten times as long: that job may be the very signal the stopped work waits
            // for, behind a slow frame's replay (a headset's two eyes, a heavy scene: 90-200 ms). Made to go past it there, that work
            // read the memory as submitted, before the game wrote its frame's camera, lighting and foliage into it: 1 frame in 4
            // with Threaded rendering in VR (the scene a camera update back, lit from another, foliage flickering). Idle (no job),
            // hold_ms as before: a load that waits for work only a present makes go still goes on)
            else if (const auto now = std::chrono::steady_clock::now();
                     now >= blocked_since + std::chrono::milliseconds(hold_ms()) &&
                     (!have || now >= blocked_since + std::chrono::milliseconds(10 * (int64_t)hold_ms())))
                drain(3);
        }
        if (!have) {
            update_blocked();
            std::lock_guard lk(q_mu);
            q_busy = false;
            if (q_jobs.empty()) q_idle.notify_all();   // (the waiters look at blocked_n themselves: wait_queue_empty)
            q_done.notify_all();
            continue;
        }
        // (RX_VK_TIMELINE: one frame's jobs every 240 presents: when the game handed each over, how long it waited
        // for the replay thread, how long it took, its draws; the present's time is 0)
        static const bool timeline = getenv("RX_VK_TIMELINE") != nullptr;
        static const bool timeline_late = timeline && atoi(getenv("RX_VK_TIMELINE")) >= 2;
        const auto t_start = std::chrono::steady_clock::now();
        int64_t d0 = 0, x;
        if (timeline) draw_stats(&d0, &x, &x, &x);
        // (Triforce, 11-14, diagnostics) RX_VK_FT=<present>: from that present on, RX_VK_FT_N presents (8): each job of this
        // thread at its start and its end, by the host's clock (QueryPerformanceCounter ms, the last 100 s): the renderer's
        // half of the host's frame trace (HOS_FT, nvn_native.c)
        static const int64_t ft_from = getenv("RX_VK_FT") ? atoll(getenv("RX_VK_FT")) : -1;
        static const int64_t ft_n = getenv("RX_VK_FT_N") ? atoll(getenv("RX_VK_FT_N")) : 8;
        const bool ft = ft_from >= 0 && presents >= ft_from && presents < ft_from + ft_n;
        const auto ft_ms = [] {
            return (double)(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() %
                            100000000000ll) / 1e6;
        };
        static const char* const kinds[] = {"submit", "present", "texture released", "program released", "register texture",
                                            "register sampler", "event signal"};
        int64_t ft_d0 = 0;
        if (ft) {
            draw_stats(&ft_d0, &x, &x, &x);
            if (j.kind == JOB_SUBMIT || j.kind == JOB_PRESENT || j.kind == JOB_EVENT_SIGNAL)
                logf("ft %.3f job> %s value %llu queue %#llx (handed over %.2f ms ago; GPU done up to %llu)", ft_ms(),
                     kinds[j.kind], (unsigned long long)j.value, (unsigned long long)j.queue,
                     std::chrono::duration<double, std::milli>(t_start - j.queued).count(), (unsigned long long)completed());
        }
        run_job(j);
        update_blocked();
        if (ft && (j.kind == JOB_SUBMIT || j.kind == JOB_PRESENT || j.kind == JOB_EVENT_SIGNAL)) {
            int64_t ft_d1 = 0;
            draw_stats(&ft_d1, &x, &x, &x);
            logf("ft %.3f job< %s value %llu: %lld draws, %d queues stopped, GPU done up to %llu", ft_ms(), kinds[j.kind],
                 (unsigned long long)j.value, (long long)(ft_d1 - ft_d0), blocked_n.load(), (unsigned long long)completed());
        }
        if (j.kind == JOB_PRESENT && presents % 3600 == 0) log_order_stats();
        if (timeline && (j.kind == JOB_SUBMIT || j.kind == JOB_PRESENT)) {
            struct T { char k; double q, s, e; int64_t d; size_t h; };
            static std::vector<T> frame;
            const auto t_end = std::chrono::steady_clock::now();
            int64_t d1 = 0;
            draw_stats(&d1, &x, &x, &x);
            auto ms = [](auto a) { return std::chrono::duration<double, std::milli>(a.time_since_epoch()).count(); };
            frame.push_back({j.kind == JOB_SUBMIT ? 's' : 'p', ms(j.queued), ms(t_start), ms(t_end), d1 - d0, j.handles.size()});
            if (j.kind == JOB_PRESENT) {
                // (RX_VK_TIMELINE=2: also every frame handed over 20 ms or more after the last one, 200 of them)
                static double last_q = 0;
                static int late_logged = 0;
                const double q_now = frame.back().q;
                const bool late = timeline_late && last_q && q_now - last_q >= 20.0 && late_logged < 200;
                if (late) late_logged++;
                last_q = q_now;
                if (presents % 240 == 0 || late) {
                    const double base = frame.back().q;
                    char line[2048];
                    int n = snprintf(line, sizeof line, "vk: timeline%s (ms from the present's hand-over):",
                                     late ? " of a late frame" : "");
                    for (const T& t : frame)
                        if (n < 1900)
                            n += snprintf(line + n, sizeof line - n, " %c q%+.1f s%+.1f e%+.1f %lldd %zuh;", t.k, t.q - base,
                                          t.s - base, t.e - base, (long long)t.d, t.h);
                    logf("%s", line);
                }
                frame.clear();
            }
        }
        std::lock_guard lk(q_mu);
        if (j.kind == JOB_PRESENT) q_presents--, q_space.notify_all();
        q_busy = false;
        q_done_upto = q_popped_max;   // ((Triforce, 12-08) every job up to here has run: wait_queue_empty's waiters look at it)
        q_idle.notify_all();
        q_done.notify_all();
    }
}

void enqueue(Job&& j) {
    j.queued = std::chrono::steady_clock::now();
    std::unique_lock lk(q_mu);
    static bool started;
    if (!started) {
        started = true;
        ::mkwvk::cxx_escape::spawn_needed("replay", replay_thread_main);
        logf("vk: the replay runs on a thread of its own (RX_VK_ASYNC=0: on the submitting thread)");
    }
    if (j.kind == JOB_PRESENT) {
        q_space.wait(lk, [] { return q_presents < presents_ahead(); });
        q_presents++;
    }
    if (j.kind == JOB_SUBMIT || j.kind == JOB_PRESENT) j.value = ++q_values;
    j.seq = ++q_seq_in;
    if (j.kind == JOB_SUBMIT && j.queue) q_last_async[j.queue] = j.value;
    if (j.kind == JOB_SUBMIT && wait_notes_on()) {   // ((Triforce) noted until it is replayed whole: async_wait_done)
        wait_notes.add(j.value, j.waits_told, j.waits.data(), (int)j.waits.size());
        wait_notes_n.store((int)wait_notes.pending.size() + (wait_notes.over ? 1 : 0), std::memory_order_release);
    }
    q_jobs.push_back(std::move(j));
    q_count.fetch_add(1, std::memory_order_release);
    q_cv.notify_one();
}

void wait_queue_empty() {
    if (!async_on()) {
        // A catch-up (a queue finish, a CPU read back of what the GPU wrote, a pool remapped) used to force every queue
        // stopped at an event wait past it. The work those waits are for is mostly not submitted yet (the waiting thread is the one
        // that submits it), so the stopped submission went on without it and its lit passes read what that work makes before it
        // was made: the scene black, or grey, or blown out for a frame, every other frame for seconds at a time in Kokiri Forest
        // once the game ran at 60 fps (at 4-8 fps the work had always come first). Measured over 70 s of Kokiri gameplay: 10000-
        // 40000 waits gone past and 250-1100 flashing frames before, ~300 and ~65 now, 60 fps either way. A catch-up now lets on the
        // waits that are met; what stays stopped goes on with its own queue's work, a present, or sync_watch's hold_ms as before.
        // RX_VK_CATCHUP_FORCE=1: forced, as before.
        static const bool force = getenv("RX_VK_CATCHUP_FORCE") != nullptr;
        if (force) return sync_drain(2);
        if (!blocked_n.load()) return;
        std::lock_guard lk(sync_order_mu);
        burst_begin(0);
        schedule();
        burst_end();
        update_blocked();
        return;
    }
    std::unique_lock lk(q_mu);
    if (async_unforced()) {   // (what was handed over, replayed as far as its waits allow: nothing made to go past one)
        // ((Triforce, 12-08) What was handed over BEFORE this call, by the jobs' places (q_seq_in), not a moment with the queue
        // empty and the thread idle: at the title's black screen the game hands a frame over every few milliseconds, and such
        // a moment came so rarely that the waiter, woken a moment late each time, found the next frame's job taken and slept
        // again. The game's loading threads sat in WriteTexels this way for good (#bug-tracker "Black screen at start": the
        // lab's stuck start, one call 30,006 ms in this wait, the queue empty and the GPU done whenever it was looked at),
        // on PCs whose screen runs at 144 Hz or more mostly, and until a change of the window's pacing (Alt+Tab) left a gap.
        // The queue empty still ends it as before. RX_VK_QUEUE_EMPTY_MOMENT=1: that moment alone, as before)
        static const bool moment = getenv("RX_VK_QUEUE_EMPTY_MOMENT") && atoi(getenv("RX_VK_QUEUE_EMPTY_MOMENT")) != 0;
        const uint64_t mine = q_seq_in;
        q_idle.wait(lk, [mine] { return (q_jobs.empty() && !q_busy) || (!moment && q_done_upto >= mine); });
        return;
    }
    drain_waiters++;   // (stopped submissions go on now: replay_thread_main)
    q_cv.notify_all();
    q_idle.wait(lk, [] { return q_jobs.empty() && !q_busy && blocked_n.load() == 0; });
    drain_waiters--;
}
/// (work handed to the replay thread and not yet recorded)
bool replay_behind() {
    if (!async_on()) return blocked_n.load() > 0;
    std::lock_guard lk(q_mu);
    return !q_jobs.empty() || q_busy || blocked_n.load() > 0;
}

// ---- (Triforce) RX_VK_GATE_WAIT_MS (gate_wait.h): a submission that begins with a wait for the CPU's signal waits for it at the
// submit, before its capture, after NX2navi's gate_wait_ms ----
/// What an op is to the gate's look for the wait a command buffer begins with: 1 state the replay only stores, 2 a wait, 0 else
int gate_kind(uint32_t op) {
    switch (op) {
    case NOP_BEGIN: case NOP_JUMP: case NOP_CALL: case NOP_SET_RT: case NOP_VIEWPORTS: case NOP_SCISSOR: case NOP_DEPTH_RANGE:
    case NOP_BIND_PROGRAM: case NOP_BIND_STATE: case NOP_BIND_VATTR: case NOP_BIND_VSTREAM: case NOP_BIND_VBUF: case NOP_BIND_UBO:
    case NOP_BIND_SSBO: case NOP_BIND_TEX: case NOP_BIND_SAMP: case NOP_BIND_IMG: case NOP_BIND_BUFS: case NOP_STENCIL:
    case NOP_POLY_OFFSET: case NOP_SET_TEX_POOL: case NOP_SET_SAMP_POOL: case NOP_COPY_STRIDE: case NOP_BLEND_COLOR:
    case NOP_DEPTH_CLAMP: case NOP_RASTER_DISCARD: case NOP_PRIMITIVE_RESTART: case NOP_PUSH_CONST: case NOP_UI_TAG:
        return 1;
    case NOP_WAIT_EVENT: return 2;
    default: return 0;
    }
}
int64_t gate_clock_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
std::atomic<int64_t> gate_n{0}, gate_ns{0}, gate_outs{0}, gate_all{0}, gate_all_outs{0};
std::atomic<bool> gate_off{false};
/// The submitting thread, before the order lock and the capture (submit_q): waits for the CPU's signal of the event the submission's
/// first command buffer begins with a wait for, when the replay would stop there; at most the bound. Several threads submit: atomics
void gate_wait_signal(const uint64_t* handles, int n) {
    static const int64_t cap_ns = [] {
        const int ms = gate_wait::ms(getenv("RX_VK_GATE_WAIT_MS"));
        if (ms) logf("vk: RX_VK_GATE_WAIT_MS=%d: a submission that begins with a wait for an event the game signals from the CPU waits "
                     "for the signal at its submit, %d ms at most, before its capture", ms, ms);
        return (int64_t)ms * 1000000;
    }();
    if (!cap_ns || n < 1 || !handles[0] || !sync_waits_on() || gate_off.load(std::memory_order_relaxed)) return;
    const uint8_t* const w = gate_wait::first_wait(reinterpret_cast<const uint8_t*>(handles[0]), gate_kind);
    if (!w) return;
    const nvn_p_wait_event ev = wait_at(w);
    {   // (only where the replay would stop at it, for an event the CPU signals; a replay under way elsewhere: as before)
        std::unique_lock lk(sync_order_mu, std::try_to_lock);
        if (!lk || wait_met_at(w)) return;
        std::lock_guard ek(ev_cpu_mu);
        if (!cpu_events.count(ev.gpu)) return;
    }
    const int64_t t0 = gate_clock_ns();
    bool met = false;
    for (uint32_t i = 0;; i++) {   // (no lock held: the event's word in the game's memory, which the CPU's signal writes)
        uint32_t v = 0;
        host->gpu_read(ev.gpu, &v, 4);
        if (event_wait_met(v, ev.mode, ev.value)) {
            met = true;
            break;
        }
        if ((i & 15) == 15 && gate_clock_ns() - t0 >= cap_ns) break;
        if (i < 20000) gate_wait::pause();
        else std::this_thread::yield();
    }
    gate_ns.fetch_add(gate_clock_ns() - t0, std::memory_order_relaxed);
    const int64_t all = gate_all.fetch_add(1, std::memory_order_relaxed) + 1;
    const int64_t all_outs = met ? gate_all_outs.load(std::memory_order_relaxed) : gate_all_outs.fetch_add(1, std::memory_order_relaxed) + 1;
    if (!met) gate_outs.fetch_add(1, std::memory_order_relaxed);
    if (!met && gate_wait::off_after(all, all_outs) && !gate_off.exchange(true))
        logf("vk: RX_VK_GATE_WAIT_MS: %lld of %lld waits for the CPU's signal ran out: off for this run (the signal comes after the "
             "submit returns)", (long long)all_outs, (long long)all);
    if (gate_n.fetch_add(1, std::memory_order_relaxed) + 1 == 600) {   // (the thread whose wait ends the window logs it)
        const int64_t wn = gate_n.exchange(0), wns = gate_ns.exchange(0), outs = gate_outs.exchange(0);
        logf("vk: RX_VK_GATE_WAIT_MS: %lld submissions waited for the CPU's signal before their capture, %.2f ms on average; %lld ran "
             "out and went as before", (long long)wn, wn ? (double)wns / (double)wn / 1e6 : 0.0, (long long)outs);
    }
}

std::mutex submit_order_mu;   // (captures and submits queued in the same order)
void submit_q(const uint64_t* handles, int n, uint64_t queue) {
    if (!async_on()) {
        gate_wait_signal(handles, n);   // ((Triforce) RX_VK_GATE_WAIT_MS, off unless set: before the order lock and the capture)
        std::lock_guard order(sync_order_mu);
        ReplayPin pin;   // (the capture and the replay on the replay's core)
        // (the replay here is on the submitting thread, but the game's other threads go on writing their next frames: a pool
        // synced from guest memory later in the frame read those. The capture is taken here too)
        // (EvilOOT) on by default: without it every mirror sync read guest memory as it was at the replay, the game's later
        // frames. OoT's GPU culling alternates two list sets: every other frame its setup read the next frame's records,
        // counted into the other set, and the foliage, grass, characters and particles of that frame were never drawn.
        // With it the syncs take the submits' captures, as the console's GPU sees its memory. RX_VK_SYNC_CAPTURE=0: off.
        static const bool capture = !getenv("RX_VK_SYNC_CAPTURE") || atoi(getenv("RX_VK_SYNC_CAPTURE")) != 0;
        // (lab: a delay on the presenting thread's first submit of a frame, or on another thread's (the game's main thread))
        lab_ab::delay(GetCurrentThreadId() == lab_ab::pres_thread.load(std::memory_order_relaxed) ? "submit_pres" : "submit_main");
        // (HOS_NVN_HOLD=2: a held submit, its game thread already running again: every page copied before the replay)
        // (RX_VK_HELD_BEHIND, default on; =0: every page copied before the replay. A held submit's copies left behind too, as a game
        // thread's own submit leaves them: the game's thread runs on either way, and the copy only ends later. Lab 11-20, 3+3 interleaved
        // runs at the owner's Market spot: 76.2 -> 77.1 fps, 1% low 57.2 -> 59.2, never below the other way in a round, the picture right)
        static const bool held_behind = !getenv("RX_VK_HELD_BEHIND") || atoi(getenv("RX_VK_HELD_BEHIND")) != 0;
        if (capture) memory_capture_submit(!tl_submit_held || held_behind);
        // ((Triforce) its copies left to the helpers while this thread replays (vk_memory.cpp BehindCopy) are all made before it
        // goes back to the game: what the game writes after its submit never reaches them. RX_VK_CAPTURE_BEHIND=0: none left)
        struct CopiesDone {
            ~CopiesDone() { memory_capture_copies_done(); }
        } copies_done;
        // (RX_VK_SUBMIT_DELAY_US=<us> (a test): a console's GPU starts later than this replay does. Does what a submission reads
        // arrive just after it, from the game's other threads?)
        static const int delay_us = getenv("RX_VK_SUBMIT_DELAY_US") ? atoi(getenv("RX_VK_SUBMIT_DELAY_US")) : 0;
        if (delay_us) {
            const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(delay_us);
            while (std::chrono::steady_clock::now() < until) std::this_thread::yield();
        }
        if (sync_waits_on()) {
            static std::once_flag watch;
            std::call_once(watch, [] {
                // ((Triforce) RX_VK_SYNC_WATCH_EVENT: before the watch, which reads it once)
                order_watch_on.store(sync_watch_event_on(), std::memory_order_release);
                if (order_watch_on.load()) ::mkwvk::cxx_escape::spawn_needed("order", sync_watch_by_event);
                else ::mkwvk::cxx_escape::spawn_needed("order", sync_watch);
            });
            std::vector<uint64_t> h(handles, handles + std::max(n, 0));
            const uint64_t value = ++q_values;
            if (queue) {
                q_last[queue] = value;
                value_queue[value] = queue;
                while (value_queue.size() > 8192) value_queue.erase(value_queue.begin());
            }
            submit_job(h, value, queue);
            update_blocked();
            return;
        }
        return do_submit(handles, n);
    }
    std::lock_guard lk(submit_order_mu);
    lab_ab::delay("submit_game");   // (lab: the game's thread at a hand-over to the replay thread)
    // (the pages as they are now, on the game's thread: vk_memory.cpp)
    // (Triforce, async_rules.h 2) Its copies shared with the copy helpers, as the submitting thread's replay has them
    // (BehindCopy), and all of them made before the hand-over: the game goes on writing once this returns, and the replay
    // thread takes a capture whose copies are whole. RX_VK_ASYNC_CAPTURE_BEHIND=0: every copy on this thread, as before
    static const bool behind = async_rules::on_unless_zero(getenv("RX_VK_ASYNC_CAPTURE_BEHIND"));
    if (behind) {
        memory_capture_submit(true);
        memory_capture_copies_done();
    } else {
        memory_capture_submit();
    }
    Job j{JOB_SUBMIT};
    j.handles.assign(handles, handles + std::max(n, 0));
    j.queue = queue;
    if (tl_submit_waits_told) {   // ((Triforce) the host's word for this submit: mkwvk_submit_waits, just before it)
        j.waits.swap(tl_submit_waits);
        j.waits_told = true;
        tl_submit_waits_told = false;
        tl_submit_waits.clear();
    }
    enqueue(std::move(j));
}
void submit(const uint64_t* handles, int n) {
    submit_q(handles, n, 0);
}
void present(const nvn_tex* t, const int crop[4]) {
    programs_presented();   // ((Triforce) the programs' life: whether the game is in a load, vk_programs.h)
    memory_cap_present();   // (RX_VK_CAP_ONLY_GPU: its counts every 10 s)
    if (!async_on()) {
        std::lock_guard order(sync_order_mu);
        ReplayPin pin;   // (the frame's last replays and the present on the replay's core)
        lab_ab::pres_thread.store(GetCurrentThreadId(), std::memory_order_relaxed);
        lab_ab::delay("present");   // (lab: the presenting thread, once a frame, under the replay's lock)
        if (sync_waits_on()) {
            if (vk_ft_on()) vk_ft("pdrain>");
            drain(0);   // (the frame's work whole before it is shown)
            lab_ab::delay("present_after");   // ((Triforce, 11-22, REPLAY-51) the lab: d_present's control, just after the wait
            if (vk_ft_on()) vk_ft("pdrain<");
            update_blocked();
            present_value = ++q_values;
            return do_present(t, crop);
        }
        return do_present(t, crop);
    }
    Job j{JOB_PRESENT};
    if (t) j.tex = *t, j.has_tex = true;
    if (crop) std::memcpy(j.crop, crop, sizeof j.crop), j.has_crop = true;
    enqueue(std::move(j));
}
void texture_released_of(const nvn_tex* t) {
    if (!t) return;
    tex_pages_add(t, -1);
    texture_warm_gone(t);   // ((Triforce, 11-22, TEX-23) and forgotten)
    if (!async_on()) {
        // (PR 430: after the stopped work that may use it, when it goes on. The lock is held_mu, only while queues are
        // stopped: sync_order_mu, taken on every release, made the thread finalizing textures (OptimizeChangeBank) wait for whole
        // submissions being replayed under it, 45% of its time in Kokiri. A release just after the stopped work went on waits
        // for the next update_blocked: the next submit or present)
        // ((Triforce, 11-22, the performance audit's MEM-85) RX_VK_RELEASE_QUEUE=1: to the replaying thread, stopped queue or not,
        // with this call's write generation; unset, way() is the old decision: release_queue.h)
        const release_queue::Way way = release_queue::way(release_queue_on(), hold_releases(), sync_waits_on(), blocked_n.load() != 0);
        if (way == release_queue::Way::Queued) {
            {
                std::lock_guard hl(held_mu);
                queued_tex_releases.push_back({*t, memory_generation_any_thread()});
                queued_releases.fetch_add(1, std::memory_order_release);
            }
            release_count(-1);
            return;
        }
        if (way == release_queue::Way::Held) {
            {
                std::lock_guard hl(held_mu);
                held_tex_releases.push_back(*t);
            }
            if (++st_held_releases % 2000 == 1) logf("vk: releases kept for stopped work: %lld", (long long)st_held_releases.load());
            return;
        }
        const auto r0 = std::chrono::steady_clock::now();   // ((Triforce, 11-22, MEM-85) the old way's time, counted)
        sync_drain(1);   // (after the stopped work that may use it)
        do_texture_released(t);
        release_count(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - r0).count());
        return;
    }
    Job j{JOB_TEXTURE_RELEASED};
    j.tex = *t, j.has_tex = true;
    enqueue(std::move(j));
}
void program_released_locked(const nvn_prog* p) {
    if (!p) return;
    programs_freed(p);   // ((Triforce) the program's life: the game's call, now; the replay's part follows in order below)
    if (!async_on()) {
        // ((Triforce, 11-22, MEM-85) RX_VK_RELEASE_QUEUE=1: to the replaying thread, as texture releases)
        const release_queue::Way way = release_queue::way(release_queue_on(), hold_releases(), sync_waits_on(), blocked_n.load() != 0);
        if (way == release_queue::Way::Queued) {
            {
                std::lock_guard hl(held_mu);
                queued_prog_releases.push_back(*p);
                queued_releases.fetch_add(1, std::memory_order_release);
            }
            release_count(-1);
            return;
        }
        if (way == release_queue::Way::Held) {   // (PR 430: as texture releases, on held_mu)
            {
                std::lock_guard hl(held_mu);
                held_prog_releases.push_back(*p);
            }
            st_held_releases++;
            return;
        }
        const auto r0 = std::chrono::steady_clock::now();   // ((Triforce, 11-22, MEM-85) the old way's time, counted)
        sync_drain(1);
        do_program_released(p);
        release_count(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - r0).count());
        return;
    }
    Job j{JOB_PROGRAM_RELEASED};
    j.prog = *p;
    enqueue(std::move(j));
}
// ---- texture and sampler registrations: in order with the submits ----
// A registration took effect at once, on the game's thread, while the replay recorded submits up to two presents
// older: the game, which registers the slots of its next frames as it builds them (sets of render targets at each
// dynamic-resolution step), had the frame being recorded sample the next ones' textures, of another size: its
// picture went to pieces below or above a line (edges clamped into stripes, the sky's or fog's colour, the shadows
// dark) for a frame, with the size changes (every few frames when the resolution swung). Now they are jobs, applied
// where the game made them among its submits, as finalized textures already were. RX_VK_REGISTER_AT_ONCE=1: as before.
bool register_at_once() {
    static const bool v = getenv("RX_VK_REGISTER_AT_ONCE") != nullptr;
    return v;
}
void register_texture_queued(int id, const nvn_tex* t, const nvn_view* v) {
    if (!async_on() || register_at_once()) return register_texture_locked(id, t, v);
    if (id < 0 || id >= (1 << 20) || !t) return;
    t = (const nvn_tex*)descriptor_ok(t, sizeof(nvn_tex));
    if (!t) return;
    v = (const nvn_view*)descriptor_ok(v, sizeof(nvn_view));
    Job j{JOB_REGISTER_TEXTURE};
    j.id = id, j.tex = *t;
    if (v) j.view = *v, j.has_view = true;
    enqueue(std::move(j));
}
void event_signal_queued(uint64_t gpu, uint32_t value) {
    if (!async_on()) {
        {
            std::lock_guard lk(ev_cpu_mu);
            ev_cpu_pending.emplace_back(gpu, value);
            ev_cpu_captures[gpu] = memory_captures_begun();   // (after the game's writes for it: cpu_signal_uncaptured)
            ev_cpu_any.store(true, std::memory_order_release);
        }
        // ((Triforce, 11-22, SYNC-29) counted for the reads' gate, AFTER it is queued: a look that notes this count finds the
        // signal in the list. Counted first, a look could publish a signal it never saw
        ev_cpu_signals.fetch_add(1, std::memory_order_release);
        // ((Triforce, 11-22, SYNC-59) a queue is stopped: the order thread is woken to look now, not at its next sleep's
        // end. After the store, with ev_cpu_mu let go: the thread it wakes takes that lock to read the signal)
        if (blocked_n.load(std::memory_order_relaxed) && order_wake_on())
            if (const HANDLE wake = order_wake_event.load(std::memory_order_acquire)) SetEvent(wake), st_wake_sets.fetch_add(1, std::memory_order_relaxed);
        // ((Triforce, RX_VK_SYNC_WATCH_EVENT=1) with a queue stopped, the watch is woken to look (sync_watch). The count above, a
        // full fence, then blocked_n: a queue that stops just now is either seen here, or its update_blocked sees the count
        if (order_watch_on.load(std::memory_order_acquire)) {
            std::atomic_thread_fence(std::memory_order_seq_cst);
            if (blocked_n.load()) sync_watch_kick();
        }
        return;   // (sync_watch or the next submit lets the stopped ones on: not this thread, ~1.7 ms a frame of the critical path)
    }
    Job j{JOB_EVENT_SIGNAL};
    j.ev_gpu = gpu, j.ev_value = value;
    // (Triforce, 11-14) The game writes what a queue's work reads after it submitted that work, up to this signal (OoT's
    // presentation queue waits for its frame's data this way): the console's GPU reads memory after its wait. The submitting
    // thread's replay takes a capture when a stopped queue goes on from a CPU event (resume_queue, RX_VK_RESUME_CAPTURE); the
    // replay thread took none, and what went on from the wait read the frame before's fog and exposure: a frame's flash, 27
    // cell blinks in 6,600 frames at the Market against none. Here the capture is taken at the signal itself, on the game's
    // thread, where the data is as the game means it, and the replay thread takes it in at the signal's place among its
    // jobs. Only while the thread has work behind it: with none, the next submit's own capture has it all
    // (Triforce, async_rules.h 1) And only when a submission handed over before this signal may still wait for this event: one
    // handed over after it has its own capture, taken after the game's writes up to here.
    // ((Triforce, 11-20) The look, the capture and the job's place in the queue are one step, under submit_order_mu, the lock a
    // hand-over takes for its capture and its job. A submission is noted only at its enqueue, after its capture and that capture's
    // copies: a signal that looked without the lock missed one between the two, took no capture, and could even be queued ahead of
    // it, so that the submission went past its wait on memory from before the writes the signal stands for (the frame-before's
    // data the capture at the signal is for). Lock order as submit_q's: submit_order_mu, then q_mu)
    static const bool capture = !getenv("RX_VK_RESUME_CAPTURE") || atoi(getenv("RX_VK_RESUME_CAPTURE")) != 0;
    if (capture && async_unforced()) {
        std::lock_guard order(submit_order_mu);
        const int64_t signals = st_signals.fetch_add(1, std::memory_order_relaxed) + 1;
        const bool behind = replay_behind();
        bool take = behind;
        if (behind && wait_notes_on()) {
            std::lock_guard nk(q_mu);
            take = async_rules::capture_at_signal(true, true, wait_notes, gpu);
        }
        if (behind && !take) st_signal_captures_left.fetch_add(1, std::memory_order_relaxed);
        if (signals % 20000 == 0)
            logf("vk: the replay thread: %lld signals of the CPU's so far: %lld took a capture on the game's thread, %lld left it out "
                 "(no submission handed over waits for the event: RX_VK_ASYNC_EVENT_NOTES)", (long long)signals,
                 (long long)st_signal_captures.load(std::memory_order_relaxed) + (take ? 1 : 0),
                 (long long)st_signal_captures_left.load(std::memory_order_relaxed));
        if (take) {
            st_signal_captures.fetch_add(1, std::memory_order_relaxed);
            j.ev_capture = memory_capture_submit();   // (captures and jobs in one order: submit_order_mu, held above)
        }
        enqueue(std::move(j));
        return;
    }
    enqueue(std::move(j));
}
void register_sampler_queued(int id, const nvn_samp_par* p) {
    if (!async_on() || register_at_once()) return register_sampler(id, p);
    if (id < 0 || id >= (1 << 12) || !p) return;
    p = (const nvn_samp_par*)descriptor_ok(p, sizeof(nvn_samp_par));
    if (!p) return;
    Job j{JOB_REGISTER_SAMPLER};
    j.id = id, j.samp = *p;
    enqueue(std::move(j));
}
uint64_t fence() { return async_on() || sync_waits_on() ? q_values.load() : pushed.load(); }
uint64_t get_pushed() { return fence(); }

// (a parallel replay's segments) each recording's init command pool and buffer: made with RX_VK_PARALLEL only (par_threads
// is the process's), last in replay_start, which runs once a process. All or none: a failure gives back what was made and
// the start fails, as with the recordings' other pools. Kept as long as the device, like those
void init_pools_destroy() {
    for (Recording& r : recordings) {
        if (r.init_pool) vkDestroyCommandPool(dev.device, r.init_pool, nullptr);   // (its command buffer with it)
        r.init_pool = VK_NULL_HANDLE, r.init = VK_NULL_HANDLE;
    }
}
bool init_pools_make(const VkCommandPoolCreateInfo& pi) {
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    for (Recording& r : recordings) {
        VkCommandPool pool = VK_NULL_HANDLE;   // (the outputs are kept only on success)
        VkCommandBuffer cb = VK_NULL_HANDLE;
        if (vkCreateCommandPool(dev.device, &pi, nullptr, &pool) != VK_SUCCESS) {
            init_pools_destroy();
            return false;
        }
        r.init_pool = ai.commandPool = pool;
        if (vkAllocateCommandBuffers(dev.device, &ai, &cb) != VK_SUCCESS) {
            init_pools_destroy();
            return false;
        }
        r.init = cb;
    }
    return true;
}

} // namespace

bool replay_start() {
    menu_init();
    if (opts.reshade) reshade::select(opts.reshade);   // ((Triforce) the saved ReShade preset, prepared at the first gameplay picture)
    if (!memory_init() || !vma_init(instance_proc())) return false;
    {   // ((Triforce) the guest page table made now, before a shader is translated: the stages that read global memory through it
        // alone (mma_layout.h graphics_table_loads, mesh_fallback_pages) would read address 0 without it, so without one they
        // search the storage buffers instead)
        using namespace Shader::Backend::SPIRV;
        if ((graphics_table_loads || mesh_fallback_pages) && !memory_guest_pages()) {
            graphics_table_loads = 0, mesh_fallback_pages = false;
            logf("vk: no guest page table: global loads search the storage buffers (RX_VK_GP_TABLE and RX_VK_MESH_PAGES not taken)");
        }
    }
    VkSemaphoreTypeCreateInfo ti{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    ti.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    VkSemaphoreCreateInfo tsi{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    tsi.pNext = &ti;
    if (vkCreateSemaphore(dev.device, &tsi, nullptr, &timeline) != VK_SUCCESS) return false;
    if (vkCreateSemaphore(dev.device, &tsi, nullptr, &batch_tl) != VK_SUCCESS) batch_tl = VK_NULL_HANDLE;
    if (vkCreateSemaphore(dev.device, &tsi, nullptr, &rec_timeline) != VK_SUCCESS) rec_timeline = VK_NULL_HANDLE;
    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pi.queueFamilyIndex = dev.queue_family;
    pi.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    int slot = 0;
    for (Recording& r : recordings) {
        r.slot = slot++;
        VkFenceCreateInfo rfi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (vkCreateFence(dev.device, &rfi, nullptr, &r.fence) != VK_SUCCESS) return false;
        if (vkCreateCommandPool(dev.device, &pi, nullptr, &r.pool) != VK_SUCCESS) return false;
        if (vkCreateCommandPool(dev.device, &pi, nullptr, &r.upload_pool) != VK_SUCCESS) return false;
        ai.commandPool = r.pool;
        ai.commandBufferCount = 1;
        vkAllocateCommandBuffers(dev.device, &ai, &r.cmd);
        ai.commandPool = r.upload_pool;
        vkAllocateCommandBuffers(dev.device, &ai, &r.upload);
    }
    ai.commandBufferCount = 1;
    for (Frame& f : frames) {
        if (vkCreateCommandPool(dev.device, &pi, nullptr, &f.pool) != VK_SUCCESS) return false;
        ai.commandPool = f.pool;
        vkAllocateCommandBuffers(dev.device, &ai, &f.cmd);
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        vkCreateFence(dev.device, &fi, nullptr, &f.done);
        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        vkCreateSemaphore(dev.device, &si, nullptr, &f.acquired);
    }
    if (par_threads_max() >= 2 && !init_pools_make(pi)) return false;   // (last: nothing after it fails and leaves them made)
    logf("vk: replay ready (%s; push descriptors %s (%u), extended dynamic state 3 %s, custom border colours %s)",
         dev.offscreen ? "offscreen" : "window", dev.push_descriptor ? "yes" : "no", dev.max_push_descriptors,
         dev.eds3_blend ? "yes" : "no", dev.custom_border_color ? "yes" : "no");
    return true;
}

/// (hookshot) The host's camera jitter (nx2/oot_jitter.py, host/rx_backend.c): the scene's size while a temporal upscaler
/// draws, NVIDIA DLSS or AMD FSR 4 (vk_temporal.cpp) or AMD FSR 3.1 (vk_fsr3_inputs.cpp), whichever it is (one at a time: the
/// Upscaler row); 0, no jitter, otherwise
void jitter_sample(MkwVkJitter* out) {   // ((Triforce, version 22) the same, one whole sample: temporal_jitter.h
    *out = temporal_jitter_sample();
    if (!out->width) *out = fsr3_inputs::jitter_sample();
}

int jitter_option(int id) {
    const int axis = id - HOS_OPT_DLSS_JITTER_W;
    const uint32_t d = temporal_jitter_size(axis);
    return (int)(d ? d : fsr3_inputs::jitter_size(axis));
}
// ((Triforce, 12-08) A stuck start's look at the replay (host/mkw_glue.c, with the boot stall's thread dump: HOS_OPT_REPLAY_LOG):
// the jobs handed over and not run, and each queue stopped at a wait with the event it waits for and the value that event has
// now. Taken with the locks only when they come free within 200 ms; a lock held that long is said instead
void replay_state_log() {
    int jobs = -1, presents_held = -1;
    bool busy = false;
    for (int k = 0; k < 200 && jobs < 0; k++) {
        if (q_mu.try_lock()) {
            jobs = (int)q_jobs.size(), presents_held = q_presents, busy = q_busy;
            q_mu.unlock();
        } else {
            Sleep(1);
        }
    }
    const double held_ms = blocked_n.load() ? std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - blocked_since).count() : 0;
    logf("vk: the replay (a stuck start's look): the replay thread %s; jobs handed over and not run %d (presents among them %d)%s; "
         "submissions handed out %llu, the GPU done up to %llu; queues stopped %d (for %.0f ms)", async_on() ? "on" : "off", jobs,
         presents_held, busy ? ", one running" : "", (unsigned long long)q_values.load(), (unsigned long long)completed(),
         blocked_n.load(), held_ms);
    bool locked = false;
    for (int k = 0; k < 200 && !locked; k++) {
        locked = sync_order_mu.try_lock();
        if (!locked) Sleep(1);
    }
    if (!locked) {
        logf("vk: the replay (a stuck start's look): the order's lock was held 200 ms: its queues not read");
        return;
    }
    for (const auto& [queue, q] : qruns) {
        if (!q.blocked()) continue;
        if (q.waiting && q.p) {
            const nvn_p_wait_event w = wait_at(q.p);
            logf("vk:   queue %#llx stopped at submission %llu (command buffer %d), waiting for event %#llx mode %u value %u (has %u); "
                 "%zu submissions behind it", (unsigned long long)queue, (unsigned long long)q.value, q.cb, (unsigned long long)w.gpu,
                 w.mode, w.value, event_value_in(ev_values, w.gpu), q.later.size());
        } else {
            logf("vk:   queue %#llx: %zu submissions behind an earlier stop, the oldest %llu", (unsigned long long)queue, q.later.size(),
                 (unsigned long long)q.oldest());
        }
    }
    sync_order_mu.unlock();
}

// ((Triforce, 11-27) the files still being written when the exit's wait ended (option_set's HOS_OPT_EXITING): the host asks
// for it (option HOS_OPT_EXITING) and then ends the process without the libraries' unloading, host/hos_relaunch.c
static std::atomic<int> exit_cut{0};

void fill_replay_table(MkwVkRenderer& t) {
    t.stats = stats;
    t.nvn_submit = submit;
    t.nvn_submit_q = submit_q;
    t.nvn_fence_q = fence_q;
    t.nvn_fence = fence;
    t.nvn_pushed = get_pushed;
    t.nvn_replayed = get_replayed;
    t.nvn_wait = wait_counted;
    t.wait_writebacks_reading = wait_writebacks_reading;
    t.nvn_finish = finish;
    t.nvn_present = present;
    t.nvn_register_texture = register_texture_queued;
    t.nvn_event_signal = event_signal_queued;
    t.option = [](int id) -> int {   // (3: the fixed path's scale in 1/10000, vk_menu.cpp; DLAA: full scale, vk_dlss.cpp)
        // ((Triforce, 11-27) host/hos_relaunch.c: a write cut at the exit; RX_VK_LAB_EXIT_CUT=1: as if one was (the lab's test)
        if (id == HOS_OPT_EXITING) return exit_cut.load() + (getenv("RX_VK_LAB_EXIT_CUT") && atoi(getenv("RX_VK_LAB_EXIT_CUT")) > 0);
        if (id == 11) return opts.stick_dead_zone;
        if (id == HOS_OPT_LSTICK_ZONE) return std::clamp(opts.lstick_dead_zone, -1, 50) + 1;   // (0: none of its own)
        if (id == HOS_OPT_RSTICK_ZONE) return std::clamp(opts.rstick_dead_zone, -1, 50) + 1;
        if (id == HOS_OPT_PROMPTS) return opts.prompts;   // ((Triforce) the Button prompts row now: host/prompts.c live_face)
        if (id == HOS_OPT_RUMBLE_CURVE) return std::clamp(opts.rumble_curve, 20, 150);
        if (id == HOS_OPT_RUMBLE_TRIGGERS) return opts.rumble_triggers != 0;
        if (id == HOS_OPT_WALK_KEY) return opts.walk_key;
        if (id == HOS_OPT_WALK_SCALE) return std::clamp(opts.walk_scale, 20, 90);
        if (id == HOS_OPT_CHEAT_HEARTS) return menu_heart_protection();
        if (id == HOS_OPT_CHEAT_FLIGHT) return menu_player_flight();
        if (id == HOS_OPT_CHEAT_ACTION) return menu_take_cheat_action();
        if (id == HOS_OPT_CHEAT_CAMERA) return menu_free_camera();
        if (id == HOS_OPT_DEBUG_ASK) return menu_take_debug_ask();     // (Triforce: the Debug tab's Game flags and Cutscenes pages, host/hos_main.c)
        if (id == HOS_OPT_AMIIBO_ASK) return menu_take_amiibo_ask();   // (and its Scan amiibo page, host/nn_nfp.c)
        // ((Triforce) 11-24) Vibration (host/vibration.h), RenHDrum's DualSense HD Haptics, and what plays the controller
        // used last as the host wrote it back
        if (id == HOS_OPT_VIBRATION) return std::clamp(opts.vibration, 0, 2);
        if (id == HOS_OPT_DS_HD_HAPTICS) return opts.ds_hd_haptics != 0;
        if (id == HOS_OPT_VIBRATION_STATUS) return menu_vibration_status_option();
        // ((Triforce) 11-24) the Controller speaker rows, packed as gpu/vk/vk_api.h says (host/pad_speaker.c)
        if (id == HOS_OPT_PAD_SPEAKER_CLASSES) {
            int packed = 0;
            for (int k = 0; k < HOS_PAD_SPEAKER_CLASS_ROWS; k++) packed |= std::clamp(opts.pad_speaker[k], 0, 2) << (2 * k);
            return packed;
        }
        if (id == HOS_OPT_PAD_SPEAKER_LEVELS)
            return std::clamp(opts.pad_speaker_volume, 0, 200) | (std::clamp(opts.pad_speaker_sync, -100, 150) + 100) << 8 |
                   std::clamp(opts.pad_speaker_headphone_volume, 0, 100) << 16;
        if (id == HOS_OPT_PAD_SPEAKER_HEADPHONES) return std::clamp(opts.pad_speaker_headphones, 0, 2);
        if (id == HOS_OPT_HDR_NATIVE) {
            // ((Triforce, 11-27, lab) RX_VK_LAB_HDR_NATIVE=1: the game told its display is HDR10 with no HDR swapchain, so it
            // makes its native HDR shaders on an SDR screen (their modules' checksums for RenoDX, RX_VK_DUMP_ALL_SPV); the
            // picture is wrong. Never for play)
            static const bool lab = getenv("RX_VK_LAB_HDR_NATIVE") && atoi(getenv("RX_VK_LAB_HDR_NATIVE")) == 1;
            return lab || (dev.hdr && opts.hdr == 2);
        }
        if (id == HOS_OPT_HDR_PEAK) return std::clamp(opts.hdr_peak, 400, 10000);
        if (id == HOS_OPT_HDR_WHITE) return std::clamp(opts.hdr_white, 80, 500);
        if (id == HOS_OPT_DISCORD) return opts.discord != 0;
        if (id == HOS_OPT_VOLUME) return std::clamp(opts.volume, 0, 100);
        if (id == HOS_OPT_MENU_SOUND) return menu_take_sound();   // (Triforce: the options' own sounds, host/menu_sound.c's thread)
        if (id == HOS_OPT_MENU_SOUND_VOLUME) return std::clamp(opts.menu_sounds, 0, 100);   // (and the Menu sounds row)
        if (id == HOS_OPT_SPRINT) return opts.sprint_button;
        if (id == HOS_OPT_SPRINT_HOLD) return opts.sprint_mode;
        if (id == HOS_OPT_SWORD_BUTTON) return opts.sword_button;
        if (id == HOS_OPT_SHIELD_BUTTON) return opts.shield_button;
        if (id == HOS_OPT_SHIELD_CROUCH) return opts.shield_crouch;
        if (id == HOS_OPT_RSTICK_MODE) return opts.rstick_mode;
        if (id == HOS_OPT_DPAD) return opts.radial_dpad;
        if (id == HOS_OPT_RIGHT_HANDED) return opts.right_handed != 0;
        if (id == HOS_OPT_LEDGE_JUMP) return opts.ledge_jump;
        if (id == HOS_OPT_NP_FRIENDLY_FIRE) return opts.np_friendly_fire;
        if (id == HOS_OPT_NP_SCALING) return opts.np_scaling;
        if (id == HOS_OPT_NP_ENEMY_DAMAGE) return opts.np_enemy_damage;
        if (id == HOS_OPT_NP_ENEMY_SPEED) return opts.np_enemy_speed;
        if (id == HOS_OPT_NP_BOSS_HP) return opts.np_boss_hp;
        if (id == HOS_OPT_NP_BOSS_DAMAGE) return opts.np_boss_damage;
        if (id == HOS_OPT_NP_BOSS_SPEED) return opts.np_boss_speed;
        if (id == HOS_OPT_NP_ENEMY_SCALE_MODE) return opts.np_enemy_scale_mode;
        if (id == HOS_OPT_NP_BOSS_SCALE_MODE) return opts.np_boss_scale_mode;
        if (id == HOS_OPT_NP_ENEMY_DMG_MODE) return opts.np_enemy_dmg_mode;
        if (id == HOS_OPT_NP_ENEMY_SPEED_MODE) return opts.np_enemy_speed_mode;
        if (id == HOS_OPT_NP_BOSS_DMG_MODE) return opts.np_boss_dmg_mode;
        if (id == HOS_OPT_NP_BOSS_SPEED_MODE) return opts.np_boss_speed_mode;
        if (id == HOS_OPT_NP_BLEEDOUT) return opts.np_bleedout;
        if (id == HOS_OPT_NP_FAIRY_RECHARGE) return opts.np_fairy_recharge;
        if (id == HOS_OPT_NP_FAIRY_HEAL) return opts.np_fairy_heal;
        if (id == HOS_OPT_NP_ENEMY_LOGIC) return opts.np_enemy_logic;
        if (id == HOS_OPT_NP_BOSS_LOGIC) return opts.np_boss_logic;
        if (id == HOS_OPT_NP_MINI_LOGIC) return opts.np_mini_logic;
        if (id >= HOS_OPT_NP_MINI_SET && id < HOS_OPT_NP_MINI_SET + 6) return opts.np_mini_set[id - HOS_OPT_NP_MINI_SET];
        if (id >= HOS_OPT_NP_TARGET_BASE && id < HOS_OPT_NP_TARGET_BASE + OOT_TARGET_COUNT * 6)
            return opts.df_tgt.v[(id - HOS_OPT_NP_TARGET_BASE) / 6][(id - HOS_OPT_NP_TARGET_BASE) % 6];
        if (id >= HOS_OPT_NP_TARGET_ON_BASE && id < HOS_OPT_NP_TARGET_ON_BASE + OOT_TARGET_COUNT) return opts.df_tgt.on[id - HOS_OPT_NP_TARGET_ON_BASE];
        if (id == HOS_OPT_AIM_VIEW) return opts.aim_view;
        if (id == HOS_OPT_ESS_TURN) return opts.ess_turn;
        if (id == HOS_OPT_DISPLAY_CAP) return fps_cap::of_display(display_refresh_mhz());   // (Monitor's rate: host/nn_vi.c fps_max)
        // ((Triforce) the HUD position and Menu sides rows as they are now: host/hos_wide_ui.c, each present)
        if (id == HOS_OPT_HUD_POSITION) return opts.wide_hud;
        if (id == HOS_OPT_MENU_SIDES) return opts.wide_menus;
        if (id == HOS_OPT_FPS_CAP_ROW) return opts.fps_cap;   // ((Triforce) host/nn_vi.c: the cap in play)
        if (id >= HOS_OPT_HUD_PLACEMENT && id <= HOS_OPT_HUD_MINIMAP) return menu_hud_option(id);   // ((Triforce) host/hos_wide_ui.c)
        // ((Triforce, 11-22, N64 Classic, step 7) its frame rate while its 3D pass draws (n64_rules.h fps; host/nn_vi.c n64_pace_decide)
        if (id == HOS_OPT_N64_FPS) return n64_3d_now() ? n64_rules::fps(n64_look()) : 0;
        if (id == HOS_OPT_PACE_START) return pace::frame_start();   // (Triforce: the game's frame starts, host/nn_vi.c hos_vi_native_acquire)
        if (id == HOS_OPT_PACE_STEADY) return pace::steady_held_us();   // (Triforce: the present's hold for the Steady frame rate row)
        if (id == HOS_OPT_SHARE_ASK) return menu_take_share_ask();   // (Triforce: the System tab's save rows, host/save_share.c)
        if (id == HOS_OPT_BUG_SHOT) return menu_bug_shot();   // (and a bug capture's picture: host/bug_capture.c)
        if (id == HOS_OPT_BUG_SETTINGS) return menu_take_bug_settings();   // ((Triforce) 11-24: and its settings changed from the defaults)
        if (id == HOS_OPT_MODCHEAT_ASK) return menu_take_mod_cheat();   // (Triforce: a mod's cheat switched on its row, host/mod_cheats.c)
        if (id == HOS_OPT_FILES_ASK) return menu_take_file_ask();   // (Triforce: the save file chosen at the title's file select, host/save_files.c)
        if (id == HOS_OPT_SHADOW_RES) return std::clamp(opts.shadow_res, 0, 2);   // ((Triforce) 11-24: host/oot_shadow.c)
        if (id == HOS_OPT_FULLSCREEN_SCREEN) return std::max(opts.fs_screen, 0);   // ((Triforce) 11-24: host/display.c)
        if (id == HOS_OPT_STARTUP_OVER) return startup_work_over.load() ? 1 : 0;   // ((Triforce, 12-08) host/startup_guard.c
        if (id == HOS_OPT_REPLAY_LOG) return replay_state_log(), 1;   // ((Triforce, 12-08) the boot stall's look at the replay
        if (id == HOS_OPT_THREADED_ANY) return threaded_on() ? 1 : 0;   // ((Triforce, 12-08) the title's guard's second step: any of
                                                                       // Threaded rendering's threads (HOS_OPT_RENDER_THREAD: its replay thread alone)
        if (id == HOS_OPT_RENDER_THREAD) return async_on() ? 1 : 0;   // ((Triforce) Threaded rendering: host/rx_backend.c rx_async_replay)
        if (id == HOS_OPT_ACH_ON) return opts.achievements != 0;   // ((Triforce) the Achievements group's rows)
        if (id == HOS_OPT_ACH_NOTICES) return opts.achievement_notices != 0;
        if (id == HOS_OPT_EVIL_HD) return evil_hd_now();   // ((Triforce, 11-25) Evil HD's render distance: host/evil_hd.c, each frame)
        if (id == HOS_OPT_ACH_ASK) return 1;   // (Triforce: this renderer shows the achievements: host/achievements.c names them)
        if (id == HOS_OPT_MODS_SELECTED) return menu_mods_selected();   // (Triforce: the Mods entry has the cursor, host/oot_menu.c)
        if (id == HOS_OPT_MODS_MUSIC) return menu_mods_music();   // ((Triforce, 11-20) the Mods screen's music, host/mods_music.c)
        if (id == HOS_OPT_TEXT_WANTED) return menu_text_wanted();   // (Triforce: the Mods screen's search takes text, host/display.c)
        if (id == HOS_OPT_HELPERS_FORCE) return par_auto() ? par_threads_max() : 0;   // ((Triforce) 11-22: host/hos_bench.c)
        if (id == HOS_OPT_MOUSE_INVERT_X) return opts.mouse_invert_x != 0;   // ((Triforce) 11-24: the Controls tab's row)
        if (id == HOS_OPT_MOUSE_ITEM_CHOICE) return opts.mouse_item_choice != 0;   // ((Triforce) Mouse turns items: host/nn_hid.c
        if (id == HOS_OPT_MENU_FACE) return menu_face_option();   // ((Triforce, 12-06) A and B in the game's menus: host/nn_hid.c)
        if (id == HOS_OPT_PAD_LAYOUT) return menu_pad_layout_option();   // ((Triforce) the Layout preset's Auto: host/nn_hid.c)
        // ((Triforce, 12-07) the benchmark's running totals, and its live trials' word: host/hos_bench.c
        if ((id >= HOS_OPT_BENCH_FRAMES && id <= HOS_OPT_BENCH_SHADER_US) || id == HOS_OPT_BENCH_SET_STATE) return menu_bench_option(id);
        if (id == HOS_OPT_HOLD_TOGGLE) {   // ((Triforce) 11-24: its Hold to toggle rows as one mask, 1 << HOS_SW_*)
            int mask = 0;
            for (int b = 0; b < 10; b++) mask |= (opts.toggle[b] != 0) << b;
            return mask;
        }
        if (id == HOS_OPT_FOV) return std::clamp(opts.fov, 50, 150);   // ((Triforce) the Field of view row, host/oot_fov.c)
        if (id == HOS_OPT_TEXT_SIZE) return std::clamp(opts.text_size, 0, 4);   // ((Triforce) the Text size row, host/oot_text_size.c)
        if (id == HOS_OPT_CAMERA_CENTERING) return opts.camera_centering != 0;   // ((Triforce) the Camera centering row, host/mouse_native.c)
        if (id == HOS_OPT_CAMERA_FOLLOW) return std::clamp(opts.camera_follow, 0, 4);   // ((Triforce, 12-04) the Camera follows again row, host/mouse_native.c)
        if (id == HOS_OPT_DAMAGE_TAKEN) return std::clamp(opts.damage_taken, 0, 3);   // ((Triforce) the Damage taken row, host/oot_damage.c)
        if (id == HOS_OPT_SKIP_OPENING) return opts.skip_opening != 0;   // ((Triforce) the Skip opening row, host/oot_opening.c)
        if (id == HOS_OPT_SKIP_TITLE) return opts.skip_title != 0;   // ((Triforce) the Skip title screen row, host/oot_autoload.c)
        if (id == HOS_OPT_AUTOSAVE) return opts.autosave != 0;   // ((Triforce) the Autosave row, host/oot_autosave.c)
        if (id == HOS_OPT_CHEAT_SPEED) return menu_link_speed();   // ((Triforce) FasterQuest's Movement speed, host/hos_main.c)
        if (id == HOS_OPT_AUDIO_OUTPUT) return opts.audio_output;   // ((Triforce) the Audio output row now: its Mono, host/nn_audio.c audio_mono)
        if (id == HOS_OPT_MUTE_BACKGROUND) return opts.mute_background != 0;   // ((Triforce) the Mute in background row, host/nn_audio.c)
        if (id == HOS_OPT_OCARINA_STICK) return opts.ocarina_stick != 0;   // ((Triforce) the Ocarina style row, host/oot_pad.c)
        if (id == HOS_OPT_MIC_GAIN) return std::clamp(opts.mic_gain, 25, 400);   // ((Triforce) the Microphone gain row, host/nn_audio_in.c)
        if (id == HOS_OPT_AMIIBO_UNLIMITED) return opts.amiibo_unlimited != 0;   // ((Triforce) the Unlimited amiibo uses row, host/oot_amiibo_uses.c)
        if (id == HOS_OPT_COMPARE_PLAY) return menu_compare_play();   // ((Triforce, 11-30) the ReShade comparison's way to play: host/nn_hid.c
        if (id == HOS_OPT_STEADY_ROW) return menu_steady_row();   // ((Triforce, 11-26) the Frame pacing row's Steady, now: host/nn_vi.c)
        // ((Triforce, 11-26) 2 and 3, the Render resolution as applied (vk_menu.h applied_resolution): host/nn_vi.c reads them
        // each frame, and the game remakes its 3D's targets when the scale changes. The 3D's full size by the applied choice
        // alone (resolution_full), not by what stands in for a while: a stand-in would remake them back and forth)
        return id == 0 ? opts.realtime : id == 1 ? menu_is_open() : id == 2 ? resolution_auto() && !resolution_full() : id == 3 ? (resolution_full() ? 10000 : resolution_scale()) : id == 4 ? opts.pad_background : id == 5 ? opts.text_speed : id == 6 ? opts.mouse_native :
               id == 7 ? opts.mouse_sens : id == 8 ? opts.mouse_invert : id == 9 ? opts.rumble : id == 16 ? opts.invert_cam_x : id == 17 ? opts.invert_cam_y : id == HOS_OPT_GYRO ? opts.gyro : id == HOS_OPT_GYRO_SENS_X ? opts.gyro_sens_x : id == HOS_OPT_GYRO_SENS_Y ? opts.gyro_sens_y : id == HOS_OPT_GYRO_INV_X ? opts.gyro_inv_x : id == HOS_OPT_GYRO_INV_Y ? opts.gyro_inv_y : id == HOS_OPT_GYRO_DEADZONE ? opts.gyro_deadzone :
               id == HOS_OPT_DLSS_JITTER_W || id == HOS_OPT_DLSS_JITTER_H || id == HOS_OPT_DLSS_JITTER_PHASES ? jitter_option(id) : 0;
    };
    // ((Triforce, 11-22, N64 Classic) a point of the window, the cursor's, to where its TV showed the picture's (host/oot_menu.c:
    // the game's own menus under the TV's curve)
    t.screen_point = [](int* x, int* y, int w, int h) { n64_screen_point(x, y, w, h); };
    // ((Triforce) the control bridge, host/control.c: called only with HOS_CONTROL set)
    t.frame_info = frame_info;
    t.shot = shot_ask;
    t.setting = menu_setting;
    t.setting_set = menu_setting_set;
    t.jitter_sample = jitter_sample;   // ((Triforce, version 22)
    t.option_set = [](int id, int value) {
        if (id == HOS_OPT_EXITING) {   // ((Triforce, handoff §8) the files threads of their own are writing, finished first)
            const file_writers::Stopped s = file_writers::stop(file_writers::exit_wait_ms());
            exit_cut.store(s.left);
            if (s.left || s.waited_ms >= 1 || s.refused)
                logf("vk: exit: the files being written on threads of their own were waited for %.0f ms%s (%d not begun; "
                     "RX_VK_WRITERS_WAIT_MS)", s.waited_ms, s.left ? (", " + std::to_string(s.left) + " still under way: cut, "
                     "their old files stay").c_str() : "", s.refused);
        }
        if (id == HOS_OPT_EXITING) framegen_exiting();   // (Triforce: no call into AMD's frame generation library from here on)
        if (id == HOS_OPT_EXITING) pace::exiting();   // (Triforce: RivaTuner Statistics Server's profile gets back what it held)
        if (id == HOS_OPT_EXITING) return dlssg::shutdown();   // (the process is about to exit: host/hos_relaunch.c)
        if (id == HOS_OPT_PACE_PERIOD) return pace::set_period_ns(value);   // (Triforce: the period the host paces by, vk_pace.cpp)
        if (id == HOS_OPT_PACE_MOVIE) return pace::set_movie(value);        // (and whether a movie plays)
        if (id == HOS_OPT_PACE_STEADY) return pace::set_steady(value);      // ((Triforce) and whether it is the Steady frame rate row's)
        if (id == HOS_OPT_HELPERS_FORCE) return par_forced.store(value < 0 ? -1 : value ? 1 : 0, std::memory_order_relaxed);
        menu_option_set(id, value);
    };
    t.nvn_register_sampler = register_sampler_queued;
    t.nvn_set_texture_pool_size = set_texture_pool_size;
    t.nvn_texture_released = texture_released_of;
    t.nvn_program_released = program_released_locked;
    t.nvn_program_created = programs_created;   // ((Triforce) version 20: vk_programs.h)
    t.nvn_ahead_ok = ahead_ok;   // ((Triforce, 12-03) host/nvn_native.c HOS_SYNC_AHEAD_LR)
    t.radial_menu = radial_menu_table;   // ((Triforce, version 27) the radial menus: radial_menu.cpp, host/radial_menu_game.c)
    programs_life_on();
    t.nvn_read_texels = read_texels;
    t.nvn_write_texels = write_texels;
    t.nvn_invalidate = invalidate;
    t.nvn_pool_created = memory_pool_created;
    t.guest_imported = memory_guest_imported;
    t.nvn_vmap_changing = vmap_changing;
    t.nvn_texture_created = texture_created_of;
    t.xr = vk_xr_table;   // (Triforce VR: vk_xr.cpp)
    t.radial_menu = radial_menu_table;   // (Triforce: radial_menu.cpp)
}

std::atomic<bool> par_active{false};
std::atomic<int64_t> par_lock_wait_ns{0}, par_locks{0};
std::recursive_mutex& par_mutex() {
    return par_mu;
}
int64_t par_now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
int par_spin() {
    static const int n = std::max(0, getenv("RX_VK_PARLOCK_SPIN") ? atoi(getenv("RX_VK_PARLOCK_SPIN")) : 4000);
    return n;
}

} // namespace mkwvk

// (HOS_NVN_HOLD=2, host/nvn_native.c held_flush_why) the submits this thread replays next are held ones: the game's thread that made
// them is already running again, so their capture copies every page before the replay (no copies left behind it: capture_behind.h's
// rule is that nothing the game writes after its submit reaches them, which holds only while the submitting thread waits). Looked up
// by name (host/rx_backend.c rx_nvn_submit_held): an older executable never calls it
extern "C"
#ifdef _WIN32
__declspec(dllexport)
#else
__attribute__((visibility("default")))
#endif
void mkwvk_submit_held(int on) {
    mkwvk::tl_submit_held = on != 0;
}
// (Triforce, async_rules.h) host/rx_backend.c's rx_nvn_submit_waits and rx_nvn_replay_idle_wait, found by name (MkwVkHost and
// MkwVkRenderer stay as they are): the events the submit a thread is about to make waits for, and the present poll's wait for
// the replay thread. Both do nothing with the replay on the submitting thread
extern "C"
#ifdef _WIN32
__declspec(dllexport)
#else
__attribute__((visibility("default")))
#endif
void mkwvk_submit_waits(const uint64_t* events, int n) {
    mkwvk::submit_waits(events, n);
}
extern "C"
#ifdef _WIN32
__declspec(dllexport)
#else
__attribute__((visibility("default")))
#endif
int mkwvk_replay_idle_wait(uint64_t timeout_ns) {
    return mkwvk::replay_idle_wait(timeout_ns) ? 1 : 0;
}
// ((Triforce, 11-22, the performance audit's THREAD-25) host/rx_backend.c's rx_nvn_invalidate asks first, found by name as the two
// above (MkwVkRenderer stays as it is; an older executable never asks): 1 when the invalidate has nothing to wait for and need not
// be made. invalidate_quick has the rule
extern "C"
#ifdef _WIN32
__declspec(dllexport)
#else
__attribute__((visibility("default")))
#endif
int mkwvk_invalidate_quick(uint64_t gpu, uint64_t size) {
    return mkwvk::invalidate_quick(gpu, size);
}
// ((Triforce VR) the submission being replayed now (and the present being made, in do_present), on one counter: a scene's camera
// seen in the replay is matched to the present it belongs to (vk_xr.cpp vk_xr_scene_camera, vk_xr_capture), with the render thread
// a frame behind the game too
extern "C" uint64_t vk_replay_value_now(void) { return mkwvk::rec_value_now; }
// ((Triforce VR, 12-17) vk_xr.cpp vk_xr_capture: the headset's left picture for the frame log, RX_VK_FRAMELOG_XR)
extern "C" void vk_framelog_xr_box(VkCommandBuffer cb, VkImage img, VkImageLayout layout, uint32_t w, uint32_t h) {
    mkwvk::framelog_xr_box(cb, img, layout, w, h);
}
extern "C" int vk_replay_async_on(void) { return mkwvk::async_on() ? 1 : 0; }   // ((Triforce VR) the render thread on: vk_draw.cpp xr_hold_on
