// The lit variants of the Ray tracing rows that change the game's own lighting programs (vk_rt.h): global illumination adds a
// term to a lit fragment stage's ambient light, and the reflections replace its environment-map lookup with a traced one. The
// rows change while the game runs, so a program is not patched when it is translated (every player's programs would carry it,
// rows on or off, and a row would take a restart): a patched copy of it, a variant, is made the first time a draw wants it and
// drawn with once its own pipelines are built (vk_draw.cpp draw: its graphics pipeline and, for the mesh fallback, its compute
// pipelines, each on a worker behind every build of the game's own, jobs_push_late). Until then the program's own is drawn with, so a row switched on shows no gap.
//
// A variant is a Program of its own: its fragment stage's module is made again from the stage's SPIR-V (the packed copy the
// program holds, or the program cache's record: vk_shader.cpp program_cache_stage_code) with the patches; its other stages share
// the program's packed copies (or, where the program keeps its modules, have modules of their own made the same way). Its variant
// number differs from the program's, so its pipelines have keys of their own, and none of them is noted in the pipeline state
// lists (vk_draw.cpp graphics_pipeline). Its layout has the patches' descriptor sets after the program's own (lit_sets), bound by
// the draw's hooks (gi_bind_set, refl_bind_set).
// (Triforce) What a variant carries beyond a Program (its sets) is kept here, beside it: sizeof(Program) is in the program cache's
// stamp, and a field more would throw every player's caches away (vk_shader.h). A program whose fragment stage is RenoDX's (set 1
// is RenoDX's then: vk_renodx.h) takes no patch.
#include "vk_rt.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "vk_internal.h"
#include "vk_jobs.h"
#include "vk_shader.h"
#include "vk_work.h"   // (after the others: its module destructions drain the recorder first, RX_VK_RECORDER=defer)

namespace mkwvk::rt {
namespace {

/// A variant: the program, and its sets
struct LitProgram {
    Program p;
    LitSets sets;
};

enum class Made : uint8_t { None, Building, Ready, Impossible };
struct Slot {
    Made made = Made::None;
    std::unique_ptr<LitProgram> program;
};
struct Entry {
    const Program* plain = nullptr;
    Slot slot[4];   // (by the rows wanted: 1 global illumination, 2 reflections, 3 both)
};

std::mutex mu;
std::unordered_map<uint64_t, Entry> entries;   // (by the program's key and variant)
std::vector<std::unique_ptr<LitProgram>> let_be;  // (variants of a program that is gone: a pipeline may still name one, so they stay)

// (Triforce) The variants made, by their Program's address: an open table written under mu, read with no lock (lit_sets, once a
// draw with the rows on). A variant is never freed (let_be), so an entry never goes. Full: the variant is not used (Impossible)
constexpr size_t kTable = 1u << 14;
std::atomic<const LitProgram*>* table = nullptr;   // (made with the first variant)
std::atomic<bool> any_made{false};
size_t table_slot(const void* p) { return (size_t)(((uint64_t)(uintptr_t)p * 0x9e3779b97f4a7c15ull) >> 50) & (kTable - 1); }
/// (mu held) v into the table; false: full
bool table_put(const LitProgram* v) {
    if (!table) {
        table = new std::atomic<const LitProgram*>[kTable];
        for (size_t i = 0; i < kTable; i++) table[i].store(nullptr, std::memory_order_relaxed);
    }
    for (size_t k = 0, i = table_slot(&v->p); k < kTable / 2; k++, i = (i + 1) & (kTable - 1))
        if (!table[i].load(std::memory_order_relaxed)) {
            table[i].store(v, std::memory_order_release);
            any_made.store(true, std::memory_order_release);
            return true;
        }
    return false;
}

uint64_t entry_key(const Program& p) { return (p.key * 0x9e3779b97f4a7c15ull) ^ (p.variant + 0x517cc1b727220a95ull); }

/// What make() reads of a program, copied while the program is known to stand (lit_variant, under the draw that names it): the
/// late job runs after, when the program may have been made again or let go, so it reads this copy alone. The stages' packed
/// copies are shared (a store lives as long as a stage holds it); their modules are not taken (one the program keeps goes with it)
std::unique_ptr<Program> snapshot(const Program& plain) {
    auto c = std::make_unique<Program>();
    c->key = plain.key, c->variant = plain.variant;
    c->failed = plain.failed, c->compute = plain.compute;
    c->stages = plain.stages;
    for (Stage& st : c->stages) st.module = VK_NULL_HANDLE;
    c->workgroup = plain.workgroup, c->shared_memory = plain.shared_memory;
    c->mesh = plain.mesh;
    c->fallback = plain.fallback, c->fallback_task = plain.fallback_task, c->fallback_topology = plain.fallback_topology;
    c->fallback_vertices_per_workgroup = plain.fallback_vertices_per_workgroup;
    c->fallback_record_words = plain.fallback_record_words, c->fallback_payload_words = plain.fallback_payload_words;
    c->fallback_task_threads = plain.fallback_task_threads;
    c->answers = plain.answers, c->questions = plain.questions;
    std::copy(std::begin(plain.codes), std::end(plain.codes), std::begin(c->codes));
    return c;
}

/// The variant for `bits` of plain (a snapshot), or null: the program takes no patch, or a stage's SPIR-V is not to be had
std::unique_ptr<LitProgram> make(const Program& plain, int bits) {
    if (plain.failed || plain.compute || plain.stages.empty()) return nullptr;
    size_t fragment = plain.stages.size();
    for (size_t k = 0; k < plain.stages.size(); k++) {
        if (plain.stages[k].renodx) return nullptr;   // ((Triforce) RenoDX's stage: its set 1 is RenoDX's, vk_draw.cpp ensure_layout)
        if (plain.stages[k].vk_stage == VK_SHADER_STAGE_FRAGMENT_BIT) fragment = k;
    }
    if (fragment == plain.stages.size()) return nullptr;
    // (the fragment stage first: most programs are not lit, and take no patch)
    std::vector<uint32_t> code;
    if (!program_cache_stage_code(plain, fragment, code)) return nullptr;
    bool gi = false;
    uint32_t refl = 0;
    if (bits & 1) gi = gi_patch_fragment(code);
    if (bits & 2) refl = refl_patch_fragment(code, gi);
    if (!gi && !refl) return nullptr;

    auto lv = std::make_unique<LitProgram>();
    Program* v = &lv->p;
    v->key = plain.key;
    v->stages = plain.stages;
    v->workgroup = plain.workgroup, v->shared_memory = plain.shared_memory;
    v->mesh = plain.mesh;
    v->fallback = plain.fallback, v->fallback_task = plain.fallback_task, v->fallback_topology = plain.fallback_topology;
    v->fallback_vertices_per_workgroup = plain.fallback_vertices_per_workgroup;
    v->fallback_record_words = plain.fallback_record_words, v->fallback_payload_words = plain.fallback_payload_words;
    v->fallback_task_threads = plain.fallback_task_threads;
    v->answers = plain.answers, v->questions = plain.questions;
    std::copy(std::begin(plain.codes), std::end(plain.codes), std::begin(v->codes));
    lv->sets.gi = gi, lv->sets.refl = (uint8_t)refl;
    // (a number of its own: its pipelines are keyed by it)
    v->variant = plain.variant ^ (0x5254000000000000ull | (uint64_t)bits << 48 | 0x4c49);
    bool ok = true;
    for (size_t k = 0; k < v->stages.size() && ok; k++) {
        Stage& st = v->stages[k];
        st.module = VK_NULL_HANDLE;
        if (k != fragment && st.code) continue;   // ((Triforce) the program's packed copy, shared: StageModule makes its module)
        std::vector<uint32_t> own;
        const std::vector<uint32_t>* words = &code;
        if (k != fragment) {
            ok = program_cache_stage_code(plain, k, own);
            words = &own;
        }
        st.code.reset();   // (its module stays: nothing lets it go or makes it again)
        st.module = ok ? make_program_module(*words, plain.key) : VK_NULL_HANDLE;
        ok = ok && st.module != VK_NULL_HANDLE;
    }
    if (!ok) {
        for (Stage& st : v->stages)
            if (!st.code && st.module) stage_module_destroy(st.module), st.module = VK_NULL_HANDLE;
        return nullptr;
    }
    v->ready.store(true, std::memory_order_release);
    return lv;
}

/// ((Triforce) the draws' way to a made variant without the lock: a few of the last found, a thread's own, checked against the
/// program's key and variant (a program made again at the same address with the same two is the same program: its variant
/// stands for it). The table above is the place of record)
struct Recent {
    const Program* plain = nullptr;
    uint64_t key = 0, variant = 0;
    int bits = 0;
    Program* v = nullptr;
};
thread_local Recent recent[64];

}   // namespace

LitSets lit_sets(const Program& p) {
    if (!any_made.load(std::memory_order_acquire)) return {};
    for (size_t k = 0, i = table_slot(&p); k < kTable / 2; k++, i = (i + 1) & (kTable - 1)) {
        const LitProgram* v = table[i].load(std::memory_order_acquire);
        if (!v) return {};
        if (&v->p == &p) return v->sets;
    }
    return {};
}

Program* lit_variant(const Program& plain) {
    const int m = mode();
    int bits = ((m & kGI) ? 1 : 0) | ((m & kRefl) ? 2 : 0);
    if (!bits || !scene_supported() || plain.compute || plain.failed || !plain.ready.load(std::memory_order_acquire)) return nullptr;
    // (a patch whose sets are not made yet waits for them: its draw hook makes them at the first draw after the row is on; one that
    // could not be made is not asked for: its program would name a set nothing binds)
    const int gs = (bits & 1) ? gi_state() : 1, rs = (bits & 2) ? refl_state() : 1;
    if (gs == 0 || rs == 0) return nullptr;
    if (gs == 2) bits &= ~1;
    if (rs == 2) bits &= ~2;
    if (!bits) return nullptr;
    Recent& r = recent[(((uintptr_t)&plain >> 4) * 4 + (uintptr_t)bits) & 63];
    if (r.plain == &plain && r.bits == bits && r.key == plain.key && r.variant == plain.variant) return r.v;   // (made: no lock)
    std::lock_guard lk(mu);
    Entry& e = entries[entry_key(plain)];
    if (e.plain != &plain) {   // (new, or the program was made again: what was made for the one before stays, unused)
        for (Slot& s : e.slot)
            if (s.program) let_be.push_back(std::move(s.program));
        e = Entry{};
        e.plain = &plain;
    }
    Slot& s = e.slot[bits];
    switch (s.made) {
    case Made::Ready:   // (noted for this thread's next draws of the program; the variant is never freed: let_be)
        r = {&plain, plain.key, plain.variant, bits, &s.program->p};
        return &s.program->p;
    case Made::Building:
    case Made::Impossible: return nullptr;
    case Made::None: break;
    }
    s.made = Made::Building;
    const Program* from = &plain;   // (compared, never read, in the job: the program may be gone by then)
    const uint64_t key = entry_key(plain);
    std::shared_ptr<Program> snap = snapshot(plain);
    jobs_push_late([from, snap, bits, key] {   // (behind the game's own builds: no draw waits for a variant)
        std::unique_ptr<LitProgram> v = make(*snap, bits);
        std::lock_guard lk(mu);
        if (v && !table_put(v.get())) {   // ((Triforce) the table is full: not used, never freed)
            let_be.push_back(std::move(v));
            static std::atomic<int> told{0};
            if (!told++) logf("vk: rt: the lit variants' table is full: no more are made this session");
        }
        const auto it = entries.find(key);
        if (it == entries.end() || it->second.plain != from) {   // (the program is gone meanwhile)
            if (v) let_be.push_back(std::move(v));
            return;
        }
        Slot& s = it->second.slot[bits];
        s.made = v ? Made::Ready : Made::Impossible;
        s.program = std::move(v);
        static std::atomic<int> told{0};
        if (s.program && told++ < 6)
            logf("vk: rt: the first lit variants made (program %016llx, %s%s)", (unsigned long long)snap->key,
                 (bits & 1) ? "global illumination" : "", (bits & 2) ? ((bits & 1) ? " and reflections" : "reflections") : "");
    }, nullptr, [from, bits, key] {   // (it threw: settled as Impossible, never Building for ever. Must not throw)
        std::lock_guard lk(mu);
        const auto it = entries.find(key);
        if (it != entries.end() && it->second.plain == from && it->second.slot[bits].made == Made::Building)
            it->second.slot[bits].made = Made::Impossible;
    });
    return nullptr;
}

}   // namespace mkwvk::rt
