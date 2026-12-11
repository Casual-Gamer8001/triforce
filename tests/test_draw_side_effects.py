"""CPU-only draw readiness decision check: inline fake worker completion, no Vulkan/shader execution.

The real draw decision block is extracted intact. Publication and final resource writes are CPU witnesses,
not a claim about GPU output, timing, or a reproduced game failure.

(Triforce) vk_draw.cpp's own wait counters are compiled in with it (note_wait, draw_stats3, draw_wait_split: the performance
overlay's Pipeline waits and Shader waits): the fake waits take a millisecond each, and a pipeline's must come out in
draw_wait_split's pipe_us, a translation's in its shader_us, both in draw_stats3's waits and wait_ms.
"""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = r"""
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>
#include "pipe_wait.h"
#include "translate_wait.h"
#define PROF_EXACT() ((void)0)
#define PROF_HOT(x) ((void)0)
#define SKIP_HERE() return
using VkPipeline = int;
struct Desc { bool is_written = false; };
struct Info {
    bool stores_global_memory = false;
    std::vector<Desc> storage_buffers_descriptors, image_buffer_descriptors, image_descriptors;
};
struct Stage { Info info; };
int scans, early_reads, translation_waits, pipeline_waits, draws, output, st_pending_skips;
// ((Triforce) the performance overlay's two wait counters, vk_draw.cpp's own (note_wait, draw_stats3, draw_wait_split): each
// wait the block makes is counted into the one of its kind, a pipeline's (the default WaitAll path too) into Pipeline waits,
// a translation's into Shader waits)
@WAIT_COUNTERS@
@WAIT_READERS@
// Instrument only fixture iteration: reject inspecting ordinary stages before acquire-ready publication.
struct Stages {
    std::atomic<bool>* ready;
    std::vector<Stage> values;
    auto begin() const {
        if (!ready->load(std::memory_order_acquire)) ++early_reads;
        ++scans;
        return values.begin();
    }
    auto end() const { return values.end(); }
};
struct Program {
    std::atomic<bool> ready{false};
    uint64_t key = 0;   // ((Triforce, PIPE-30) read by the bounded wait)
    bool failed = false, fallback = false, fallback_task = false, compute = false;
    int layout = 1, fallback_topology = 0;
    Stages stages{&ready, {}};
};
struct PipeEntry { std::atomic<bool> ready{false}; std::atomic<VkPipeline> pipeline{1}; };
struct Targets { bool persistent = true; void* depth = nullptr; };   // ((Triforce, PIPE-29) depth: read by the budget)
struct NvnState { struct { bool dt = false; } ds; };
struct ParLock {};
struct DrawArgs { bool indirect = true; int groups[3]{1, 1, 1}; int first_task = 0; };
int fallback_task_groups(const Program&) { std::abort(); }
// ((Triforce, 12-08) the ray tracing scene's capture pass of a native mesh draw, vk_draw.cpp rt_capture_*: never taken here)
bool rt_capture_only = false;
bool rt_capture_unready(const Program&) { return false; }
void rt_capture_drop() { std::abort(); }
void rt_capture_draw(int, NvnState&, const Program&, const DrawArgs&, const Targets&) { std::abort(); }
// (the Ray tracing rows' lit variants, vk_rt_lit.cpp: no row on here)
namespace rt {
enum : int { kGI = 4, kRefl = 8 };
struct LitSets { bool gi = false; unsigned char refl = 0; };
inline bool on() { return false; }
inline int mode() { return 0; }
inline Program* lit_variant(const Program&) { std::abort(); }
inline LitSets lit_sets(const Program&) { std::abort(); }
}
bool fallback_pipelines_made_late(Program&) { std::abort(); }
void draw(int, NvnState&, const DrawArgs&) { std::abort(); }
Program* current;
PipeEntry pipe_entry;
int effect;
Stage shader_stage(int kind) {
    Stage s;
    if (kind == 1) s.info.stores_global_memory = true;
    if (kind == 2) s.info.storage_buffers_descriptors.push_back({true});
    if (kind == 3) s.info.image_buffer_descriptors.push_back({true});
    if (kind == 4) s.info.image_descriptors.push_back({true});
    // Nonempty read-only descriptors must still qualify for the color-only control.
    if (kind == 0) s.info.storage_buffers_descriptors.push_back({false});
    return s;
}
void publish() {
    // Put the write in a later stage, not stages[0].
    current->stages.values = {Stage{}, shader_stage(effect)};
    current->ready.store(true, std::memory_order_release);
}
void jobs_wait(const std::atomic<bool>& ready) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));   // ((Triforce) a wait of its time: at least 1000 us counted)
    if (&ready == &current->ready) { ++translation_waits; publish(); }
    else { ++pipeline_waits; pipe_entry.ready.store(true, std::memory_order_release); }
}
bool targets_persistent(const Targets& at) { return at.persistent; }
// ((Triforce) pipe_wait.h's rules (tests/test_pipe_wait.py) with their defaults: a draw of these cases is no full-screen one,
// and its pass is kept exactly where its targets hold an earlier frame)
void left_out_pending() {}
const pipe_wait::Rules& pipe_rules() { static const pipe_wait::Rules r; return r; }
bool pipe_skip_new() { return true; }
bool pass_kept(const Targets& at, bool) { return at.persistent; }
bool full_screen_draw(NvnState&, const Targets&, const DrawArgs&) { return false; }
bool hold_takes_frame() { return false; }
uint64_t texture_frame_no() { return 1; }
pipe_wait::Pool& pipe_pool() { static pipe_wait::Pool p(50 * pipe_wait::kMs); return p; }
pipe_wait::Pool& pipe_last() { static pipe_wait::Pool p(40 * pipe_wait::kMs); return p; }
bool pipe_wait_for(const std::atomic<bool>&, int64_t) { std::abort(); }
// ((Triforce, 11-22, PIPE-30) RX_VK_TRANSLATE_WAIT_MS unset, as here by default: the block waits as before.
// tests/test_translate_wait.py runs it set)
int translate_wait_ms() { return 0; }
translate_wait::Notes& translate_notes() { static translate_wait::Notes n; return n; }
pipe_wait::Pool& translate_pool() { static pipe_wait::Pool p; return p; }
bool jobs_wait_for(const std::atomic<bool>&, int) { std::abort(); }
std::atomic<int64_t> st_translate_bounded{0}, st_translate_left{0};
// ((Triforce, 11-22, PIPE-29) RX_VK_PIPE_DEPTH_BUDGET unset, as here by default: depth-tested draws into new passes wait
// as before. tests/test_pipe_depth_budget.py checks the rule set)
bool pipe_depth_budget() { return false; }
bool occ_counting_now() { return false; }
bool pipe_depth_timed_out(const void*) { std::abort(); }
void pipe_depth_time_out(const void*) { std::abort(); }
std::atomic<int64_t> st_pipe_depth_waits{0}, st_pipe_depth_left{0};
void logf(const char*, ...) {}
int64_t st_pipe_new_waits, st_pipe_full_waits, st_pipe_full_held, st_pipe_full_left;
bool exposure_log_on() { return false; }
void exposure_note(NvnState&, const Program&) {}
void ensure_layout(Program&) {}
// These cases use non-fallback programs, whose topology stays unchanged.
int pipeline_topology(const Program&, int drawn) { return drawn; }
PipeEntry* graphics_pipeline(const Program&, NvnState&, const Targets&, int, const unsigned char*) { return &pipe_entry; }
@WRITES_MEMORY@
void decision(const Program* cp, const Targets& at) {
    NvnState s; DrawArgs d; int cmd = 0, topo = 0; unsigned char types[8]{};
@BLOCK@
    // Fake draw/consumer witness only: not actual GPU shader execution or resource binding.
    ++draws;
    if (effect) output = 42;
}
int failures;
void check(bool ok, const char* label) { if (!ok) { ++failures; std::printf("FAIL %s\n", label); } }
void scenario(int kind, bool translated, bool pipeline_hot, bool persistent) {
    scans = early_reads = translation_waits = pipeline_waits = draws = output = st_pending_skips = 0;
    int64_t skips0, waits0, pipe0, shader0, skips1, waits1, pipe1, shader1;
    double ms0, ms1;
    draw_stats3(&skips0, &waits0, &ms0), draw_wait_split(&pipe0, &shader0);
    Program p; current = &p; effect = kind;
    if (translated) publish();
    pipe_entry.ready.store(pipeline_hot, std::memory_order_release);
    const bool force = std::getenv("RX_VK_PIPE_SKIP") && std::atoi(std::getenv("RX_VK_PIPE_SKIP")) == 0;
    const bool legacy = std::getenv("RX_VK_PIPE_SKIP") && std::atoi(std::getenv("RX_VK_PIPE_SKIP")) == 2;
    const bool skip_unknown = legacy && !translated && persistent;
    const bool should_draw = !skip_unknown && (pipeline_hot || force || !persistent || kind != 0);
    decision(&p, {persistent});
    draw_stats3(&skips1, &waits1, &ms1), draw_wait_split(&pipe1, &shader1);
    char label[120];
    std::snprintf(label, sizeof label, "kind%d translated%d hot%d persistent%d force%d", kind, translated, pipeline_hot, persistent, force);
    const int before = failures;
    check(draws == int(should_draw), label);
    if (kind && should_draw) check(output == 42, "producer write absent at fake consumer");
    check(!early_reads, "metadata inspected before publication");
    check(translation_waits == int(!translated && !skip_unknown), "translation wait mode");
    if (pipeline_hot || force || !persistent || skip_unknown) check(scans == 0, "unnecessary classification");
    check(pipeline_waits == int(!pipeline_hot && should_draw), "pending pipeline must publish before draw");
    // ((Triforce) each wait in the counter of its kind, by draw_wait_split's outputs, and with the waits of draw_stats3)
    check(pipeline_waits ? pipe1 - pipe0 >= 1000 * pipeline_waits : pipe1 == pipe0, "a pipeline's wait is not in pipe_us (Pipeline waits) alone");
    check(translation_waits ? shader1 - shader0 >= 1000 * translation_waits : shader1 == shader0,
          "a translation's wait is not in shader_us (Shader waits) alone");
    check(waits1 - waits0 == pipeline_waits + translation_waits && ms1 - ms0 >= (pipeline_waits + translation_waits) * 1.0 &&
          ms1 - ms0 >= ((pipe1 - pipe0) + (shader1 - shader0)) / 1000.0 - 1e-9, "a wait is not counted with draw_stats3's waits and wait_ms");
    std::printf("%s %s draws%d skips%d scans%d twait%d pwait%d\n", failures == before ? "PASS" : "RED", label,
                draws, st_pending_skips, scans, translation_waits, pipeline_waits);
}
int main() {
    for (int kind = 0; kind <= 4; ++kind)
        for (bool translated : {false, true})
            for (bool hot : {false, true}) scenario(kind, translated, hot, true);
    scenario(1, true, false, false);
    scenario(1, false, false, false);
    scenario(0, false, false, false);
    std::printf("%d failures; fake CPU decision check only\n", failures);
    return failures ? 1 : 0;
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    parser.add_argument("--source", type=Path, default=ROOT)
    args = parser.parse_args()
    src = (args.source / "gpu/vk/vk_draw.cpp").read_text(encoding="utf-8")
    try:
        helper_start = src.index("static bool writes_memory(const Program& p) {")  # (its definition: a declaration comes before)
        helper_end = src.index("enum class FallbackRole", helper_start)
        start = src.index("    static const bool always_wait =", src.index("void draw(VkCommandBuffer"))
        end = src.index("    cur_program = &p;", start)
        counters_start = src.index("std::atomic<int64_t> st_waits{0}, st_wait_us{0};")
        counters_end = src.index("bool depth_aspect(VkFormat f)", counters_start)
        readers_start = src.index("void draw_stats3(int64_t* pending_skips, int64_t* waits, double* wait_ms) {")
        readers_end = src.index("bool draw_stats4(", readers_start)
    except ValueError:
        raise SystemExit("draw readiness block changed; update this test's extraction anchors") from None
    fixture = (FIXTURE.replace("@WRITES_MEMORY@", src[helper_start:helper_end]).replace("@BLOCK@", src[start:end])
               .replace("@WAIT_COUNTERS@", src[counters_start:counters_end]).replace("@WAIT_READERS@", src[readers_start:readers_end]))
    with tempfile.TemporaryDirectory(prefix="draw-side-effects-") as tmp:
        cpp, exe = Path(tmp) / "test.cpp", Path(tmp) / "test"
        cpp.write_text(fixture, encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Wno-unused-variable", "-I", str(args.source / "gpu/vk"),
                        str(cpp), "-o", str(exe)], check=True, timeout=60)
        failed = False
        for mode in (None, "0", "1", "2"):
            env = os.environ.copy()
            env.pop("RX_VK_PIPE_SKIP", None)
            if mode is not None:
                env["RX_VK_PIPE_SKIP"] = mode
            result = subprocess.run([str(exe)], env=env, capture_output=True, text=True, timeout=10)
            lines = result.stdout.splitlines()
            complete = "0 failures; fake CPU decision check only" in lines and sum(l.startswith("PASS kind") for l in lines) == 23
            ok = result.returncode == 0 and complete
            print(f"RX_VK_PIPE_SKIP={mode if mode is not None else 'unset'}: {'PASS' if ok else 'FAIL'}")
            if not ok:
                failed = True
                print("fixture failed or did not finish all 23 cases\n" + result.stdout + result.stderr)
        if failed:
            raise SystemExit(1)
    print("PASS: unknown translations wait by default; mode 2 restores their old skip; translated writers wait; hot draws do not scan stages;"
          " each wait in its counter (Pipeline waits, Shader waits)")


if __name__ == "__main__":
    main()
