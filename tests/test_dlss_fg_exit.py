"""NVIDIA DLSS frame generation through NGX (Linux) at the exit (vk_dlss.cpp dlss_fg_close, called by vk_main.cpp
mkwvk_close_asked after dlss_nr_close): its feature, and those made for another size still waiting their presents, are let go
before the process exits, only once the GPU is done with every frame that used them, the one recorded and not yet submitted
when the close came too; nothing is made or run after the close; its parameters alone are freed with no wait; a close where
nothing was made waits for nothing and says nothing; a second close waits for nothing; a renderer that stopped presenting is
left 0.5 s after its last frame, a GPU not done with it after 2 s, and a lock held by a stalled recording thread is never
waited for. Left made, the process ended with frames that used it still on the GPU while NGX's library let its memory go.

The real dlss_fg_close, dlss_fg_let_go, the start of dlss_fg_frame and FgState (vk_dlss.cpp), and later, free_dead and
temporal_idle's start (vk_temporal.cpp), compiled with a fake renderer whose GPU runs two submissions behind; no SDK, GPU or
game.

    python -I -B tests/test_dlss_fg_exit.py [--cxx g++]
"""
import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile
sys.path.insert(0, str(Path(__file__).resolve().parent))
from srccut import block, between  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]
ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    dlss = (ROOT / "gpu/vk/vk_dlss.cpp").read_text(encoding="utf-8")
    temporal = (ROOT / "gpu/vk/vk_temporal.cpp").read_text(encoding="utf-8")

    state = block(dlss, "struct FgState {") + ";\n" + block(dlss, "FgState& fgs() {") + "\n"
    frame = between(dlss, "bool dlss_fg_frame(VkCommandBuffer cmd, const DlssFgFrame& f", "    bool reset = f.reset;")
    # (past its checks and the old features' release: the feature made once (another size: the one before waits its
    # presents, as the rest of the function does), and recorded into the command buffer, as NGX_VK_EVALUATE_DLSSG would.
    # The lock goes as it returns; the command buffer is submitted later, by the caller)
    frame += r"""    if (g.feature && g.w != f.width) {
        g.old.emplace_back(g.feature, 8);
        g.feature = nullptr;
    }
    if (!g.feature) { g.feature = new NVSDK_NGX_Handle; g.w = f.width; ++made; }
    cmd->uses.push_back(g.feature);
    if (closing_started) ++evaluated_after_close;
    return true;
}
"""
    if "\nvoid dlss_fg_let_go() {\n" in dlss:
        let_go = block(dlss, "void dlss_fg_let_go() {", unique=False) + "\n"
    else:   # (before the fix: nothing is let go at the exit)
        let_go = "void dlss_fg_let_go() {}\n"
    if "\nvoid dlss_fg_close() {\n" in dlss:
        close = block(dlss, "void dlss_fg_close() {", unique=False)
        close = close.replace("std::chrono::steady_clock::now()", "fake_now()")
        close = re.sub(r"std::this_thread::sleep_for\(std::chrono::milliseconds\((\d+)\)\)", r"fake_sleep(\1)", close)
    else:
        close = "void dlss_fg_close() {}\n"

    later = block(temporal, "void later(std::function<void()> f) {")
    free_dead = block(temporal, "void free_dead(bool all) {")
    tidle = between(temporal, "void temporal_idle() {", "    if (!s.holding.load(std::memory_order_relaxed)) {") + "    return;\n}\n"

    # (DLSS 5's close marks the exit, which temporal_idle's closing branch reads: it comes first; both before the close
    # returns early when no shader preparation runs)
    closer = block((ROOT / "gpu/vk/vk_main.cpp").read_text(encoding="utf-8"), "void mkwvk_close_asked(void) {")
    nr = re.search(r"^\s*dlss_nr_close\(\);", closer, re.M)   # (a call of its own line, not a comment's)
    fgc = re.search(r"^\s*dlss_fg_close\(\);", closer, re.M)
    called = bool(nr and fgc and nr.start() < fgc.start() < closer.find("if (!prep_running.load() || prepare_stopped()) return;"))

    fixture = r"""
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <utility>
#include <vector>

struct NVSDK_NGX_Handle { bool released = false; };
struct NVSDK_NGX_Parameter { int x = 0; };
// ---- the fake renderer: recordings submitted in order, done on the GPU two submissions later ----
struct Recording { std::vector<NVSDK_NGX_Handle*> uses; uint64_t signal = 0; };
using VkCommandBuffer = Recording*;
std::deque<Recording> sent;         // (submitted, not done yet)
Recording cur;                      // (frame generation's own recording, not submitted yet)
bool cur_open = false, gpu_stuck = false;
uint64_t frame_no = 0, signaled = 0, completed = 0;
int ran_on_released = 0;
void gpu_run(size_t behind) {
    while (!gpu_stuck && sent.size() > behind) {
        for (NVSDK_NGX_Handle* f : sent.front().uses) ran_on_released += f->released;
        if (sent.front().signal) completed = sent.front().signal;
        sent.pop_front();
    }
}
void submit(Recording r) { sent.push_back(std::move(r)); gpu_run(2); }
uint64_t texture_frame_no() { return frame_no; }
uint64_t vk_retirement_value() { return signaled + 1; }   // (as vk_replay.cpp: a signal after every recording so far)
uint64_t vk_timeline_completed() { return completed; }

bool nr_closing = false;
std::atomic<uint64_t> nr_close_presents{0};
bool dlss_nr_pending() { return false; }
bool dlss_nr_closing() { return nr_closing; }
bool dlss_nr_active() { return false; }
void dlss_nr_idle() { if (nr_closing) ++nr_close_presents; }   // (DLSS 5's own is test_dlss_nr_exit.py's)
void dlss_fg_let_go();

namespace tp {   // (vk_temporal.cpp's chain state: its lock, its frees in waiting)
struct Dead { uint64_t frame, value; std::function<void()> fn; void free() { fn(); } };
struct State {
    std::mutex mu;
    std::atomic<bool> holding{false}, nr_freeing{false};
    std::vector<Dead> dead;
    bool pre_pending = false;
    struct {} pre_picture;
};
State& st() { static State s; return s; }
bool fsr3_idle() { return false; }
""" + later + free_dead + tidle + r"""
}  // namespace tp
void temporal_later(std::function<void()> f) { tp::later(std::move(f)); }

// ---- vk_dlss.cpp's ----
using VkImage = int;
using VkImageView = int;
enum VkFormat { VK_FORMAT_UNDEFINED };
struct DlssFgFrame {
    VkImage color = 1;
    VkImageView color_view = 1;
    VkFormat color_format = VK_FORMAT_UNDEFINED;
    uint32_t width = 3440, height = 1440;
    VkImage depth_image = 1, motion_image = 1;
    VkImageView depth = 1, motion = 1;
    uint32_t render_w = 1720, render_h = 720;
    bool reset = false;
};
namespace mkwvk { namespace rec { enum { B_DIRECT }; inline void boundary(int) {} } }
bool possible = true, closing_started = false;
bool fg_allowed() { return possible; }
int made = 0, released = 0, params_freed = 0, evaluated_after_close = 0, sleeps = 0, freed_in_use = 0;
std::string last_log;
void logf(const char* fmt, ...) { char b[512]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof b, fmt, a); va_end(a); last_log = b; }
void NVSDK_NGX_VULKAN_ReleaseFeature(NVSDK_NGX_Handle* f) {
    ++released;
    f->released = true;
    const auto in_use = [f](const Recording& r) { for (auto* u : r.uses) if (u == f) return true; return false; };
    bool used = cur_open && in_use(cur);
    for (const Recording& r : sent) used |= in_use(r);
    freed_in_use += used;
}
void NVSDK_NGX_VULKAN_DestroyParameters(NVSDK_NGX_Parameter* p) { ++params_freed; delete p; }
""" + state + r"""
/// (NGX asked once, as fg_probe does where DLSS-G is available: its parameters made then, before any feature)
bool fg_start(FgState& g) {
    if (!g.tried) g.tried = true, g.ok = true, g.max_frames = 3, g.params = new NVSDK_NGX_Parameter;
    return g.ok;
}
""" + frame + let_go + r"""
// (time for the close's wait: each sleep, the renderer submits what it recorded and draws a frame, when it is drawing)
std::chrono::steady_clock::time_point clock_now{std::chrono::seconds(100)};
std::chrono::steady_clock::time_point fake_now() { return clock_now; }
bool rendering = true, fixed = true;
uint32_t width = 3440;
std::function<void()> on_recorded, on_sleep;
void submit_cur() {
    if (!cur_open) return;
    cur_open = false;
    submit(std::move(cur));
    cur = {};
}
void frame() {   // (vk_replay.cpp do_present: the chain's idle first, then the game's frame and the made frames)
    if (!rendering) return;
    submit_cur();
    ++frame_no;
    tp::temporal_idle();
    Recording game;
    game.signal = ++signaled;
    submit(std::move(game));
    if (fixed) {
        cur_open = true;
        DlssFgFrame f;
        f.width = width;
        dlss_fg_frame(&cur, f, 1, 1, 5, 5);
        if (on_recorded) { auto r = std::move(on_recorded); on_recorded = nullptr; r(); }   // (the lock let go, not submitted yet)
        submit_cur();
    }
}
void fake_sleep(int ms) {
    if (on_sleep) { auto f = std::move(on_sleep); on_sleep = nullptr; f(); }
    ++sleeps; clock_now += std::chrono::milliseconds(ms);
    if (rendering) submit_cur();
    frame();
    if (sleeps > 5000) { std::printf("FAIL: the close still waits after 10 s (no stop)\n"); std::exit(1); }   // (not a hang)
}
""" + close + r"""
void close_asked() { closing_started = true; nr_closing = true; dlss_fg_close(); }   // (mkwvk_close_asked: dlss_nr_close first)

int failures = 0;
#define CHECK(c, what) do { if (!(c)) { std::printf("FAIL:%d %s\n", __LINE__, what); std::fflush(stdout); ++failures; } } while (0)
void fresh(int frames_first) {
    sent.clear(); cur = {}; cur_open = false; gpu_stuck = false;
    frame_no = signaled = completed = 0;
    ran_on_released = freed_in_use = 0;
    nr_closing = false; nr_close_presents = 0;
    tp::st().dead.clear(); tp::st().holding = false;
    FgState& g = fgs();
    g.~FgState();
    new (&g) FgState;
    possible = rendering = fixed = true; closing_started = false; width = 3440;
    made = released = params_freed = evaluated_after_close = sleeps = 0;
    on_recorded = on_sleep = nullptr;
    last_log.clear();
    for (int i = 0; i < frames_first; ++i) frame();
}
void gone(const char* what, int features = 1) {   // (let go, safely)
    for (int i = 0; i < 30; ++i) frame();
    gpu_run(0);
    CHECK(ran_on_released == 0, what);
    CHECK(freed_in_use == 0, "freed only once the GPU is done with every frame that used it");
    CHECK(released == features && params_freed == 1 && !fgs().feature && !fgs().params && fgs().old.empty(),
          "its features and parameters let go, once");
    CHECK(made == features && evaluated_after_close == 0, "not made or run again after the close");
    CHECK(last_log.find("let go for the exit") != std::string::npos, "the exit's release said in the log");
}
int main() {
    // The close comes with a frame recorded (the lock let go) and not submitted yet
    fresh(60);
    CHECK(made == 1, "the feature made in play");
    on_recorded = close_asked;
    frame();
    gone("a frame recorded before the close ran on a feature already freed");

    // The close between two frames
    fresh(60);
    close_asked();
    CHECK(released == 1, "let go before the close returns");
    gone("a frame ran on a feature already freed");

    // Frame generation no longer asked for at the close (Off, or another maker): let go by the presents alone
    fresh(60);
    on_sleep = [] { fixed = false; };
    close_asked();
    gone("let go at the exit with frame generation turned off then");

    // A feature made for another size still waiting its presents: let go with the one now
    fresh(60);
    width = 2560;
    frame();
    CHECK(made == 2 && fgs().old.size() == 1, "a feature made again for another size, the first one waiting");
    close_asked();
    gone("the waiting feature ran after it was freed", 2);

    // NGX asked, nothing made: its parameters alone, freed with no wait and no line
    fresh(0);
    fixed = false;
    for (int i = 0; i < 10; ++i) frame();
    fgs().params = new NVSDK_NGX_Parameter;
    close_asked();
    CHECK(sleeps == 0 && params_freed == 1 && released == 0 && last_log.empty(), "its parameters alone freed, with no wait");

    // Never asked, and not possible here (no NVIDIA device): no wait, no line
    for (const bool may : {true, false}) {
        fresh(0);
        fixed = false, possible = may;
        for (int i = 0; i < 60; ++i) frame();
        close_asked();
        CHECK(sleeps == 0 && released == 0 && params_freed == 0 && last_log.empty(), "never made: no wait and no line");
    }

    // Asked to close twice (Quit, then the window's close): once is enough
    fresh(60);
    close_asked();
    const int once = sleeps;
    close_asked();
    CHECK(sleeps == once && released == 1, "a second close waits for nothing");

    // A renderer that stopped presenting: left 0.5 s after its last frame
    fresh(60);
    rendering = false;
    auto started = clock_now;
    close_asked();
    CHECK(clock_now - started >= std::chrono::milliseconds(500) && clock_now - started < std::chrono::milliseconds(520),
          "the wait ends 0.5 s after the last frame presented");
    CHECK(released == 0 && last_log.find("no frame presented for 0.5 s") != std::string::npos, "left to the process's end, and said so");

    // Frames still presented, the GPU never done with them: left after 2 s at most, nothing freed under it
    fresh(60);
    gpu_stuck = true;
    started = clock_now;
    close_asked();
    CHECK(clock_now - started >= std::chrono::seconds(2) && clock_now - started < std::chrono::milliseconds(2020),
          "the wait ends after 2 s when the GPU is not done");
    CHECK(released == 0 && last_log.find("not done on the GPU within 2 s") != std::string::npos, "left to the process's end, and said so");

    // The recording thread stalled inside NVIDIA's code with the lock held: the close still ends, and never waits for it
    fresh(60);
    rendering = false;
    std::atomic<bool> held{false}, let_lock_go{false}, close_returned{false};
    std::thread recorder([&] {
        std::lock_guard lk(fgs().mu);
        held = true;
        while (!let_lock_go) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    });
    while (!held) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::thread([&] {   // (a close that waits for the lock never returns: fail rather than hang)
        for (int i = 0; i < 5000 && !close_returned; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (!close_returned) { std::printf("FAIL: the close waits for the lock, held by a stalled recording thread\n"); std::fflush(stdout); std::_Exit(1); }
    }).detach();
    started = clock_now;
    close_asked();
    close_returned = true;
    CHECK(clock_now - started >= std::chrono::milliseconds(500) && clock_now - started < std::chrono::milliseconds(520),
          "with the lock held, the wait still ends 0.5 s after the last frame presented");
    let_lock_go = true;
    recorder.join();
    rendering = true;
    for (int i = 0; i < 30; ++i) frame();
    CHECK(made == 1 && evaluated_after_close == 0 && freed_in_use == 0, "not run again after a close that found the lock held");

    if (failures) { std::printf("%d checks failed\n", failures); return 1; }
    std::puts("NGX DLSS frame generation let go at the exit once its frames are done on the GPU, and not made again: PASS");
    return 0;
}
"""
    with tempfile.TemporaryDirectory(prefix="fg-exit-") as tmp:
        src = Path(tmp) / "exit.cpp"
        exe = Path(tmp) / "exit.exe"
        src.write_text(fixture, encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                        "-Wno-unused-function", "-Wno-unused-variable", str(src), "-o", str(exe)], check=True)
        code = subprocess.run([str(exe)]).returncode
    if not called:
        print("FAIL: mkwvk_close_asked does not mark the exit (dlss_nr_close), then let NGX's DLSS frame generation go "
              "(dlss_fg_close), before it returns early")
    sys.exit(code or (0 if called else 1))


if __name__ == "__main__":
    main()
