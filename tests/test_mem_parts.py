"""What the process holds in RAM, in parts, and the rules that react to the PC's RAM running short (gpu/vk/mem_parts.h;
vk_memory.cpp memory_ram_watch and the "vk: memory, the parts" line; no game/GPU).

The header is compiled and run as it is, on authored address spaces only:
- the committed runs of a window are found from a stand-in VirtualQuery: regions that touch are joined, the window's
  edges cut them, uncommitted and reserved ones are left out, a query that fails or a region of no size ends the walk,
  and the number of regions asked is bounded;
- the sample of pages: every page asked when they are few (the answer exact), one in so many when they are many (never
  more than the bound plus one a run), each standing for the bytes up to the next, so that the estimate of the pages in
  RAM is within a stride of the truth for runs resident in part, and exact for runs resident whole or not at all;
- the rest of the address space by kind: the guest window stepped over without a query (and a region that runs into
  it cut at its start), runs of one kind joined and of two kinds not, what is not counted left out, the queries
  counted and a walk stopped by its bound told; the samples' pages summed by kind;
- the line gives each part and says "?" for what is not known, and "let go" for a pipeline cache let go, the rest's
  split by kind once it was sampled and the pipelines drawn and given back once those are known;
- the RAM's rules: short under 1.5 GB, low under 3 GB or a tenth of a PC of more than 30 GB, a copy fits with 2 GB to
  spare (and never past what is available), and the precompile keeps its pipelines only where 22 GB are available or
  held, on a PC of 20 GB or more.
Then the source: the RAM is looked at from the presents, the line is written on a thread of its own (not the thread
presenting, nor the serial job thread whose queue builds compute pipelines), the guest window walked every eighth line,
the pipeline cache let go only at the second short look in a row, the save in play and the builder behind the game ask
the RAM, the precompile's rule asks the RAM available, and each switch is in docs/development.md.
python -I -B tests/test_mem_parts.py --cxx clang++
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r"""
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>
#include "mem_parts.h"
#define CHECK(x) do { if (!(x)) { std::printf("line %d: %s\n", __LINE__, #x); return 1; } } while (0)
using namespace mem_parts;
// A stand-in address space: regions in order, each committed or not, that tile [0, top)
struct Region { uint64_t base, size; bool committed; };
struct Space {
    std::vector<Region> regions;
    size_t asked = 0;
    bool query(uint64_t at, uint64_t* base, uint64_t* size, bool* committed) {
        asked++;
        for (const Region& r : regions)
            if (at >= r.base && at < r.base + r.size) {
                *base = r.base, *size = r.base + r.size - r.base, *committed = r.committed;
                return true;
            }
        return false;
    }
};
static std::vector<Span> walk(Space& s, uint64_t lo, uint64_t hi, size_t max_queries = 1000) {
    return committed_spans(lo, hi, [&](uint64_t a, uint64_t* b, uint64_t* n, bool* c) { return s.query(a, b, n, c); }, max_queries);
}
int main() {
    const uint64_t P = 4096, MB = 1ull << 20, GB = 1ull << 30;
    {   // (runs: joined where they touch, cut by the window, the uncommitted left out)
        Space s{{{0, 8 * P, false}, {8 * P, 4 * P, true}, {12 * P, 4 * P, true}, {16 * P, 2 * P, false}, {18 * P, 6 * P, true},
                 {24 * P, 100 * P, false}}};
        std::vector<Span> v = walk(s, 0, 124 * P);
        CHECK(v.size() == 2 && v[0].lo == 8 * P && v[0].hi == 16 * P && v[1].lo == 18 * P && v[1].hi == 24 * P);
        v = walk(s, 10 * P, 20 * P);   // (a window that starts and ends inside runs)
        CHECK(v.size() == 2 && v[0].lo == 10 * P && v[0].hi == 16 * P && v[1].lo == 18 * P && v[1].hi == 20 * P);
        v = walk(s, 0, 124 * P, 3);   // (three regions asked at most)
        CHECK(s.asked && v.size() == 1 && v[0].lo == 8 * P && v[0].hi == 16 * P);
        Space gap{{{0, 4 * P, true}}};   // (a query that fails past the known regions ends the walk)
        v = walk(gap, 0, 100 * P);
        CHECK(v.size() == 1 && v[0].hi == 4 * P);
        Space none{{{0, 0, true}}};   // (a region of no size: no endless walk)
        CHECK(walk(none, 0, 100 * P).empty());
    }
    {   // (few pages: each asked, the answer exact)
        const std::vector<Span> spans{{0, 10 * P}, {20 * P, 23 * P}};
        const Plan p = sample_plan(spans, P, 1000);
        CHECK(p.committed == 13 * P && p.stride == P && p.at.size() == 13);
        std::vector<bool> in(p.at.size());
        uint64_t truth = 0;
        for (size_t i = 0; i < in.size(); i++) in[i] = i % 3 == 0, truth += in[i] ? P : 0;
        CHECK(resident_bytes(p, in) == truth);
    }
    {   // (many pages: a stride of whole pages, at most the bound plus one a run, and every byte stood for once)
        std::mt19937_64 rng(7);
        for (int round = 0; round < 200; round++) {
            std::vector<Span> spans;
            uint64_t at = 0;
            const int runs = 1 + (int)(rng() % 40);
            for (int r = 0; r < runs; r++) {
                at += (rng() % 64) * P;
                const uint64_t n = (1 + rng() % 5000) * P;
                spans.push_back({at, at + n}), at += n;
            }
            const size_t bound = 1 + rng() % 3000;
            const Plan p = sample_plan(spans, P, bound);
            CHECK(p.stride % P == 0 && p.stride >= P && p.at.size() <= bound + spans.size());
            uint64_t sum = 0;
            for (uint64_t b : p.bytes) sum += b;
            CHECK(sum == p.committed);
            // (resident: each run's first part, at random lengths: the estimate is within a stride a run of the truth)
            std::vector<uint64_t> cut;
            uint64_t truth = 0;
            for (const Span& s : spans) {
                const uint64_t c = s.lo + (rng() % ((s.hi - s.lo) / P + 1)) * P;
                cut.push_back(c), truth += c - s.lo;
            }
            std::vector<bool> in(p.at.size());
            for (size_t i = 0; i < p.at.size(); i++)
                for (size_t r = 0; r < spans.size(); r++)
                    if (p.at[i] >= spans[r].lo && p.at[i] < spans[r].hi) in[i] = p.at[i] < cut[r];
            const uint64_t est = resident_bytes(p, in);
            const uint64_t err = est > truth ? est - truth : truth - est;
            CHECK(err <= p.stride * spans.size());
            // (a run resident whole or not at all is counted exactly)
            std::vector<bool> half(p.at.size());
            uint64_t whole = 0;
            for (size_t r = 0; r < spans.size(); r += 2) whole += spans[r].hi - spans[r].lo;
            for (size_t i = 0; i < p.at.size(); i++)
                for (size_t r = 0; r < spans.size(); r += 2)
                    if (p.at[i] >= spans[r].lo && p.at[i] < spans[r].hi) half[i] = true;
            CHECK(resident_bytes(p, half) == whole);
        }
        // (the window's 9.8 GB committed, as the game's: about 32,000 pages asked)
        const Plan p = sample_plan({{0x1000000000ull, 0x1000000000ull + 9809 * MB}}, P, 32768);
        CHECK(p.at.size() <= 32769 && p.at.size() > 30000 && p.committed == 9809 * MB);
        CHECK(resident_bytes(p, std::vector<bool>(p.at.size(), true)) == 9809 * MB);
        CHECK(resident_bytes(p, {}) == 0);
        CHECK(sample_plan({}, P, 100).at.empty() && sample_plan({}, P, 100).committed == 0);
    }
    {   // (the line)
        Parts p;
        p.working_set = 20887 * MB, p.private_bytes = 39435 * MB, p.guest_committed = 9809 * MB, p.guest_resident = 7000 * MB;
        p.modules = 12000, p.module_bytes = 1500 * MB, p.packed_stages = 20000, p.packed_bytes = 520 * MB;
        p.pcache_bytes = 2618 * MB, p.pipelines = 15525, p.libraries = 3, p.system_blocks = 744 * MB;
        p.ram_avail = 547 * MB, p.ram_total = 32069 * MB;
        std::string s = line(p);
        CHECK(s.find("working set 20887 (private 39435)") != std::string::npos);
        CHECK(s.find("the game's own memory 9809 committed, 7000 of it in RAM") != std::string::npos);
        CHECK(s.find("the rest of the working set 13887: shader modules 1500 (12000 modules; 20000 stages packed in 520)") !=
              std::string::npos);
        CHECK(s.find(", the pipeline cache 2618, 15525 pipelines and 3 stage libraries kept") != std::string::npos);
        CHECK(s.find("system memory 744; RAM 547 of 32069 available") != std::string::npos);
        p.pcache_bytes = -1, p.guest_resident = -1, p.guest_committed = -1, p.system_blocks = -1;
        s = line(p);
        CHECK(s.find("the pipeline cache let go") != std::string::npos && s.find("? committed, ? of it in RAM") != std::string::npos);
        CHECK(s.find("the rest of the working set") == std::string::npos && s.find("system memory ?") != std::string::npos);
    }
    {   // (the rest of the address space, by kind: the guest window stepped over)
        struct KSpace {
            std::vector<std::pair<Region, uint8_t>> regions;
            size_t asked = 0;
            bool query(uint64_t at, uint64_t* base, uint64_t* size, uint8_t* kind) {
                asked++;
                for (const auto& [r, k] : regions)
                    if (at >= r.base && at < r.base + r.size) {
                        *base = r.base, *size = r.size, *kind = r.committed ? k : (uint8_t)kNone;
                        return true;
                    }
                return false;
            }
        };
        KSpace s{{{{0, 4 * P, true}, kExe}, {{4 * P, 4 * P, true}, kExe}, {{8 * P, 4 * P, true}, kPrivate},
                  {{12 * P, 8 * P, true}, kPrivate}, {{20 * P, 1000 * P, false}, kNone}, {{1020 * P, 4 * P, true}, kMapped},
                  {{1024 * P, 4 * P, true}, kGpuVisible}}};
        size_t queries = 0;
        bool whole = false;
        auto q = [&](uint64_t a, uint64_t* b, uint64_t* n, uint8_t* k) { return s.query(a, b, n, k); };
        std::vector<Span> v = kind_spans(0, 1028 * P, q, 100, 0, 0, &queries, &whole);
        CHECK(v.size() == 4 && whole && queries == 7);
        CHECK(v[0].lo == 0 && v[0].hi == 8 * P && v[0].kind == kExe && v[1].lo == 8 * P && v[1].hi == 20 * P && v[1].kind == kPrivate);
        CHECK(v[2].kind == kMapped && v[3].kind == kGpuVisible && v[3].hi == 1028 * P);
        // (the window [14P, 1022P) stepped over: the private run cut at its start, the mapped one begun at its end)
        s.asked = 0;
        v = kind_spans(0, 1028 * P, q, 100, 14 * P, 1022 * P, &queries, &whole);
        CHECK(whole && v.size() == 4 && v[1].hi == 14 * P && v[2].lo == 1022 * P && v[2].kind == kMapped && s.asked == queries);
        for (const Span& sp : v) CHECK(sp.hi <= 14 * P || sp.lo >= 1022 * P);
        v = kind_spans(0, 1028 * P, q, 2, 0, 0, &queries, &whole);   // (stopped by its bound: told)
        CHECK(!whole && queries == 2 && v.size() == 1);
        // (the samples summed by kind)
        const Plan pl = sample_plan({{0, 8 * P, kExe}, {8 * P, 20 * P, kPrivate}, {1020 * P, 1024 * P, kMapped}}, P, 1000);
        std::vector<bool> in(pl.at.size(), true);
        uint64_t by[kKinds]{};
        resident_by_kind(pl, in, by);
        CHECK(by[kExe] == 8 * P && by[kPrivate] == 12 * P && by[kMapped] == 4 * P && by[kGuest] == 0 && by[kGpuVisible] == 0);
        in[0] = false;
        uint64_t by2[kKinds]{};
        resident_by_kind(pl, in, by2);
        CHECK(by2[kExe] == 7 * P);
    }
    {   // (the line's split and the pipelines once known)
        Parts p;
        p.working_set = 19281 * MB, p.guest_resident = 9421 * MB;
        for (int k = 0; k < kKinds; k++) p.by_kind[k] = (int64_t)k * 100 * MB;
        p.pipelines = 14535, p.drawn = 3000, p.released = 512;
        const std::string s = line(p);
        CHECK(s.find("the rest of the working set 9860 (sampled: the program's code 200, the driver's code 300, other code 400, "
                     "mapped files and views 500, write-combined or uncached memory 600, the heaps and other private memory 700)") !=
              std::string::npos);
        CHECK(s.find("14535 pipelines and 0 stage libraries kept (3000 of the pipelines drawn; 512 no draw used given back)") !=
              std::string::npos);
        Parts q;
        CHECK(line(q).find("sampled") == std::string::npos && line(q).find("drawn") == std::string::npos);
    }
    // (the precompile's keep: 22 GB available or held, on a PC of 20 GB or more)
    CHECK(keep_all_pipelines(32 * GB, 20 * GB, 2 * GB) && !keep_all_pipelines(32 * GB, 13 * GB, 5 * GB));
    CHECK(!keep_all_pipelines(16 * GB, 30 * GB, 0) && keep_all_pipelines(64 * GB, 40 * GB, 1 * GB));
    CHECK(!keep_all_pipelines(32 * GB, 18455 * MB, 1 * GB));   // (v0.4.0-test9's start)
    // (11-18: the pipeline cache's read is not the game's room, but on AMD's driver. Panda: 18165 MB available, 7048 held, the
    // read 4747; Swampy: 19121, 7696, 4874. Both were kept and ran short; without the read neither is)
    CHECK(own_for_keep(7048 * MB, 4747 * MB, false) == 2301 * MB && own_for_keep(7048 * MB, 4747 * MB, true) == 7048 * MB);
    CHECK(own_for_keep(1 * GB, 2 * GB, false) == 0 && own_for_keep(3 * GB, 0, false) == 3 * GB);
    CHECK(keep_all_pipelines(32 * GB, 18165 * MB, 7048 * MB) && !keep_all_pipelines(32 * GB, 18165 * MB, own_for_keep(7048 * MB, 4747 * MB, false)));
    CHECK(keep_all_pipelines(32 * GB, 19121 * MB, 7696 * MB) && !keep_all_pipelines(32 * GB, 19121 * MB, own_for_keep(7696 * MB, 4874 * MB, false)));
    CHECK(keep_all_pipelines(32 * GB, 19121 * MB, own_for_keep(7696 * MB, 4874 * MB, true)));   // (AMD: as before)
    CHECK(keep_all_pipelines(64 * GB, 40 * GB, own_for_keep(6 * GB, 5 * GB, false)));   // (a 64 GB PC keeps all still)
    // (11-22: the retired imports kept for good given back all the same past the heap's high mark, or for a minute after an
    // import was refused for want of room)
    CHECK(!retired_pressed(6000 * MB, 8000 * MB, 85, 100000, 0) && retired_pressed(6801 * MB, 8000 * MB, 85, 100000, 0));
    CHECK(!retired_pressed(6800 * MB, 8000 * MB, 85, 100000, 0) && !retired_pressed(9 * GB, 0, 85, 100000, 0));
    CHECK(!retired_pressed(9 * GB, 8 * GB, 0, 100000, 0));   // (no mark: the heap says nothing)
    CHECK(retired_pressed(0, 0, 85, 100000, 100000 - 59999) && !retired_pressed(0, 0, 85, 100000, 100000 - 60000));
    CHECK(retired_pressed(1 * GB, 8 * GB, 85, 100000, 99000) && !retired_pressed(1 * GB, 8 * GB, 85, 100000, 0));
    // (11-22: every pipeline kept on a discrete GPU in a PC of under 20 GB while the game is told its mapped pages are used;
    // the switches read as the host reads them)
    CHECK(query_used_on(nullptr, nullptr, nullptr) && query_used_on("1", "5", nullptr) && query_used_on("00", nullptr, nullptr));
    CHECK(!query_used_on("0", nullptr, nullptr) && !query_used_on(nullptr, "0", nullptr) && !query_used_on(nullptr, "", nullptr));
    CHECK(query_used_on(nullptr, "0", "1") && !query_used_on(nullptr, "0", "0") && !query_used_on("0", "0", "2"));
    CHECK(keep_all_small_pc(true, 15731 * MB, true) && !keep_all_small_pc(false, 15731 * MB, true));
    CHECK(!keep_all_small_pc(true, 15731 * MB, false) && !keep_all_small_pc(true, 20 * GB, true) && !keep_all_small_pc(true, 0, true));
    // ((11-30) not on AMD's driver: the RX 580s of 16 GB kept 16,963 pipelines and ran out of RAM)
    CHECK(!keep_all_small_pc(true, 15731 * MB, true, true) && keep_all_small_pc(true, 15731 * MB, true, false));
    // (11-22: the capture's spares held to 32 MB on a small card or a PC of under 20 GB; a 16 GB PC reports ~15.7 GB)
    CHECK(spare_capped(true, 64 * GB) && spare_capped(false, 15731 * MB) && spare_capped(false, 20 * GB - 1));
    CHECK(!spare_capped(false, 20 * GB) && !spare_capped(false, 32 * GB) && !spare_capped(false, 0));
    // (the RAM's rules)
    CHECK(short_now(1535 * MB) && !short_now(1536 * MB) && short_now(0));
    CHECK(low_now(3 * GB - 1, 16 * GB) && !low_now(3 * GB, 16 * GB) && !low_now(3 * GB, 30 * GB));
    CHECK(low_now(3200 * MB, 32 * GB) && !low_now(3300 * MB, 32 * GB) && low_now(6 * GB, 64 * GB) && !low_now(7 * GB, 64 * GB));
    CHECK(copy_fits(5 * GB, 2 * GB) && !copy_fits(4 * GB, 2 * GB) && !copy_fits(1 * GB, 2 * GB) && !copy_fits(0, 1));
    CHECK(copy_fits(2 * GB + 1, 0) && !copy_fits(2 * GB, 0));
    return 0;
}
"""


def between(text, start, end):
    a = text.index(start)
    return text[a:text.index(end, a)]


def check_source():
    mem = (ROOT / "gpu/vk/vk_memory.cpp").read_text(encoding="utf-8")
    draw = (ROOT / "gpu/vk/vk_draw.cpp").read_text(encoding="utf-8")
    replay = (ROOT / "gpu/vk/vk_replay.cpp").read_text(encoding="utf-8")
    if "memory_ram_watch((uint64_t)presents);" not in between(replay, "void log_frame_stats() {", "\n}\n"):
        raise SystemExit("the RAM is not looked at from the presents")
    watch = between(mem, "void memory_ram_watch(uint64_t presents) {", "\n}\n")
    if "if (presents % 60) return;" not in watch or "if (presents % 600 == 0) memory_line_ask();" not in watch or \
            "memory_parts_line" in watch or "jobs_push" in watch:
        raise SystemExit("the RAM is looked at every present, or the memory line is written on the thread presenting or "
                         "on a job thread")
    ask = between(mem, "void memory_line_ask() {", "\n}\n")
    if "std::thread(" not in ask or "memory_parts_line();" not in ask or "line_cv.wait(" not in ask or \
            ask.index("std::thread(") > ask.index("memory_parts_line();"):
        raise SystemExit("the memory line has no thread of its own")
    if "jobs_push_serial" in mem:
        raise SystemExit("vk_memory.cpp puts work on the serial job thread, whose queue builds compute pipelines")
    if "ram_short_looks.store(short_looks, std::memory_order_relaxed);\n    if (short_looks >= 2) pcache_let_go(avail);" \
            not in watch or "short_floor ? avail < short_floor : mem_parts::short_now(avail);" not in watch or \
            "short_avail ? ram_short_looks.load(std::memory_order_relaxed) + 1 : 0;" not in watch:
        raise SystemExit("the pipeline cache is let go at a single short look, or never")
    # ((Triforce, 12-03, AMD handheld) what was made ahead has a floor of its own, also at two looks: 128 MB on AMD's
    # integrated GPUs, RX_VK_RAM_SHORT_MADE_MB over it, elsewhere the short floor's)
    made = between(mem, "static uint64_t ram_made_floor(uint64_t short_floor) {", "\n}\n")
    for need in ('ram_floor_env("RX_VK_RAM_SHORT_MADE_MB")',
                 "dev.props.vendorID != 0x1002 || dev.props.deviceType != VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) return 0;",
                 "constexpr uint64_t kAmdIntegrated = 128ull << 20;",
                 "std::min<uint64_t>(short_floor ? short_floor : mem_parts::kShortBytes, kAmdIntegrated)"):
        if need not in made:
            raise SystemExit("vk_memory.cpp ram_made_floor lacks: " + need)
    if "const bool made_avail = made_floor ? avail < made_floor : short_avail;" not in watch or \
            "ram_short_made_looks.store(made_avail ? ram_short_made_looks.load(std::memory_order_relaxed) + 1 : 0," not in watch:
        raise SystemExit("memory_ram_watch: what was made ahead does not go by its own floor at two looks")
    if "bool memory_ram_short_made() { return ram_short_made_looks.load(std::memory_order_relaxed) >= 2; }" not in mem:
        raise SystemExit("vk_memory.cpp memory_ram_short_made is not two looks")
    shader = (ROOT / "gpu/vk/vk_shader.cpp").read_text(encoding="utf-8")
    # (nothing more read ahead under the short floor; given back only under the made-ahead one)
    if "!memory_ram_low() && !memory_ram_short();" not in between(shader, "bool ahead_more_locked() {", "\n}\n"):
        raise SystemExit("vk_shader.cpp ahead_more_locked reads more ahead under the short floor")
    if "const bool short_now = memory_ram_short_made();" not in between(draw, "void warm_let_go() {", "\n}\n"):
        raise SystemExit("vk_draw.cpp warm_let_go does not go by the floor of what was made ahead")
    line = between(mem, "void memory_parts_line() {", "\n}\n")
    for call in ("sample_parts(&p, &c);", "program_module_stats(", "pipeline_parts(", "vma_system_blocks()",
                 'getenv("RX_VK_MEM_PARTS")'):
        if call not in line:
            raise SystemExit("the memory line leaves out " + call)
    parts = between(mem, "bool sample_parts(mem_parts::Parts* p, LineCost* c) {", "\n}\n")
    if "if (guest.empty() || lines++ % 8 == 0) {" not in parts or "glo, ghi, &c->other_regions" not in parts:
        raise SystemExit("the guest window is walked at every line, or the rest's walk does not step over it")
    keep = between(draw, "bool precompile_keeps_all() {", "\n}\n")
    if "mem_parts::keep_all_pipelines(ms.ullTotalPhys, ms.ullAvailPhys, own)" not in keep:
        raise SystemExit("the precompile's keep goes by the PC's total RAM, not the RAM the game can have")
    if "mem_parts::own_for_keep(ws, cache_read, amd)" not in keep or "pcache_read_ws.load()" not in keep:
        raise SystemExit("the precompile's keep counts the pipeline cache's read as room for the pipelines")
    small = "if (!e && mem_parts::keep_all_small_pc(discrete, ms.ullTotalPhys, query_on, amd)) {"
    if "const bool amd = dev.props.vendorID == 0x1002;" not in keep or \
            keep.index("const bool amd = dev.props.vendorID == 0x1002;") > keep.index(small):
        raise SystemExit("the small PC's rule is not told whether the driver is AMD's")
    if small not in keep or "VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU" not in keep or \
            not keep.index("allowed < (6656ull << 20)") < keep.index(small) < keep.index("mem_parts::keep_all_pipelines("):
        raise SystemExit("the precompile does not keep every pipeline on a discrete GPU in a PC of under 20 GB (after the card's "
                         "rule, before the RAM's, and not with RX_VK_PRECOMPILE_KEEP=auto)")
    init = between(draw, "void pcache_init() {", "\n}\n")
    if "pcache_read_ws = ws1 > ws0 ? ws1 - ws0 : 0;" not in init:
        raise SystemExit("pcache_init does not record what the cache's read added to the working set")
    save = between(draw, "void pipeline_cache_save(bool force) {", "\n}\n")
    if "if (!force && !memory_ram_fits(n)) {" not in save or save.index("memory_ram_fits(n)") > save.index("std::vector<uint8_t> data(n);"):
        raise SystemExit("the save in play fetches the cache before it asks whether a copy fits in the RAM")
    bg = between(draw, "void predict_background() {", "\n}\n")
    if "while (!prepare_stopped() && memory_ram_low()) Sleep(500);" not in bg:
        raise SystemExit("the builder behind the game does not rest while the RAM is low")
    give = between(mem, "void retired_imports_give_back() {", "\n}\n")
    if "mem_parts::retired_pressed(used, budget, high, now, refused)" not in give or "give_back = pressed;" not in give or \
            "const bool pressed_back = keep && give_back && p.mstate == Pool::MIRROR_NONE" not in give or \
            "if (keep && !retired_keep_set()) {" not in give:
        raise SystemExit("the retired imports kept for good are not given back when the system heap is full or an import was "
                         "refused (or RX_VK_KEEP_RETIRED=1 no longer keeps them always)")
    refused = between(mem, "const VkResult allocated = vkAllocateMemory(dev.device, &ai, nullptr, &p.memory);", "return false;")
    if "import_room_refused_ms.store(import_now_ms()" not in refused:
        raise SystemExit("an import refused for want of room is not noted for the retired imports' give-back")
    spare = between(mem, "uint64_t cap_spare_max() {", "\n}\n")
    if "mem_parts::spare_capped(small_card, total)" not in spare or "ram_now(&avail, &total)" not in spare or \
            spare.index('getenv("RX_VK_CAP_SPARE_MB")') > spare.index("ram_now("):
        raise SystemExit("the capture's spares are not held to 32 MB on a PC short of RAM, or RX_VK_CAP_SPARE_MB no longer "
                         "decides first")
    # ((Triforce, 12-03, AMD handheld) AMD's discrete cards keep their spares; its integrated GPUs go by the RAM like any other)
    if "const bool amd_discrete = dev.props.vendorID == 0x1002 && dev.props.deviceType != VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;" \
            not in spare or "if (!ram_now(&avail, &total) || amd_discrete) total = 0;" not in spare:
        raise SystemExit("the capture's spares on AMD: not by the RAM on its integrated GPUs, or not kept on its discrete cards")
    imports = between(mem, "void imports_give_back() {", "\n}\n")
    if 'static const bool ram_rule = getenv("RX_VK_IMPORT_RAM") && atoi(getenv("RX_VK_IMPORT_RAM")) != 0;' not in imports or \
            "if (ram_rule && calls % 256 == 0) {" not in imports:
        raise SystemExit("the imports' RAM trigger is on by default (it gave back every unbound import every ~20 s on 16 GB PCs)")
    dev_md = (ROOT / "docs/development.md").read_text(encoding="utf-8")
    for switch in ("`RX_VK_MEM_PARTS=0`", "`RX_VK_PCACHE_RAM=1`", "`RX_VK_PRECOMPILE_KEEP=1` or `0`"):
        if switch not in dev_md:
            raise SystemExit(switch + " is not in docs/development.md's switches")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    check_source()
    with tempfile.TemporaryDirectory(prefix="mem-parts-") as tmp:
        tmp = Path(tmp)
        (tmp / "t.cpp").write_text(FIXTURE, encoding="utf-8")
        exe = tmp / "mem-parts"
        subprocess.run([args.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-I" + str(ROOT / "gpu/vk"),
                        str(tmp / "t.cpp"), "-o", str(exe)], check=True)
        r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=120)
        if r.returncode:
            raise SystemExit(f"mem_parts.h: {r.stdout.strip() or r.returncode}")
    print("PASS: the guest window's committed runs are found and sampled within a stride of the truth, the memory line gives "
          "each part, and the RAM's rules react as they say")


if __name__ == "__main__":
    main()
