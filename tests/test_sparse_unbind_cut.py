"""RADV's sparse unbinds at most 8 MiB each (gpu/vk/sparse_unbind_cut.h, vk_memory.cpp sparse_unbind; no game, no GPU).

SteamOS 3.10's RADV fills an unbound range from an 8 MiB buffer of zeroes, each chunk's mapping as long as the whole unbind,
and the kernel refuses one past that buffer's end: the device was lost at the first mirror given back. RADV also joins the
binds of one info that meet, unbinds included. So on RADV every unbind is cut on the mirrors' piece edges into pieces of at
most 8 MiB (one piece when a piece is larger), and a piece that meets the unbind before it goes in an info of its own.

Compiles the header with stand-ins for the two Vulkan structures and checks: a 20 MiB unbind of 2 MiB pieces is 8 + 8 + 4,
each in its own info, at the right offsets; 320 meeting unbinds of 64 KiB in one info never make a run of more than 8 MiB in
an info and cover the same bytes; 16 MiB pieces go one an info; binds with memory and unbinds that do not meet keep their
info and their order; and the check of the sum of the sizes over every case.

    python -I -B tests/test_sparse_unbind_cut.py [--cxx g++]
"""
import argparse
import os
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r"""
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>
using VkDeviceSize = uint64_t;
using VkDeviceMemory = uintptr_t;
using VkBuffer = uintptr_t;
struct VkSparseMemoryBind { VkDeviceSize resourceOffset, size; VkDeviceMemory memory; VkDeviceSize memoryOffset; uint32_t flags; };
struct VkSparseBufferMemoryBindInfo { VkBuffer buffer; uint32_t bindCount; const VkSparseMemoryBind* pBinds; };
#include "sparse_unbind_cut.h"
using namespace mkwvk;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)
constexpr uint64_t MiB = 1ull << 20, KiB = 1ull << 10;
using Infos = std::vector<VkSparseBufferMemoryBindInfo>;
using Binds = std::vector<VkSparseMemoryBind>;
// (no info holds unbinds that meet and pass `most` together, which RADV would join into one; the bytes are the same)
void check_runs(const Infos& in, const Infos& out, uint64_t most) {
    uint64_t a = 0, b = 0;
    for (const auto& i : in) for (uint32_t k = 0; k < i.bindCount; k++) a += i.pBinds[k].size;
    for (const auto& i : out) {
        CHECK(i.bindCount > 0);
        uint64_t run = 0;
        for (uint32_t k = 0; k < i.bindCount; k++) {
            const auto& x = i.pBinds[k];
            b += x.size;
            if (x.memory) { run = 0; continue; }
            CHECK(x.size <= most);
            const bool meets = k && !i.pBinds[k - 1].memory && i.pBinds[k - 1].resourceOffset + i.pBinds[k - 1].size == x.resourceOffset;
            run = meets ? run + x.size : x.size;
            CHECK(run <= most);
        }
    }
    CHECK(a == b);
}
int main() {
    CHECK(sparse_unbind_cut::most(2 * MiB) == 8 * MiB && sparse_unbind_cut::most(64 * KiB) == 8 * MiB);
    CHECK(sparse_unbind_cut::most(3 * MiB) == 6 * MiB && sparse_unbind_cut::most(16 * MiB) == 16 * MiB && sparse_unbind_cut::most(0) == 8 * MiB);
    {   // (one unbind of 20 MiB, 2 MiB pieces: 8 + 8 + 4, an info each)
        const Binds b{{4 * MiB, 20 * MiB, 0, 0, 0}};
        const Infos in{{7, 1, b.data()}};
        Binds cb; Infos out;
        sparse_unbind_cut::cut(in, 2 * MiB, cb, out);
        CHECK(out.size() == 3);
        CHECK(out[0].buffer == 7 && out[0].bindCount == 1 && out[0].pBinds[0].resourceOffset == 4 * MiB && out[0].pBinds[0].size == 8 * MiB);
        CHECK(out[1].bindCount == 1 && out[1].pBinds[0].resourceOffset == 12 * MiB && out[1].pBinds[0].size == 8 * MiB);
        CHECK(out[2].bindCount == 1 && out[2].pBinds[0].resourceOffset == 20 * MiB && out[2].pBinds[0].size == 4 * MiB);
        check_runs(in, out, 8 * MiB);
    }
    {   // (320 meeting unbinds of 64 KiB, 20 MiB, in one info: no info's run past 8 MiB)
        Binds b;
        for (int i = 0; i < 320; i++) b.push_back({(uint64_t)i * 64 * KiB, 64 * KiB, 0, 0, 0});
        const Infos in{{9, (uint32_t)b.size(), b.data()}};
        Binds cb; Infos out;
        sparse_unbind_cut::cut(in, 64 * KiB, cb, out);
        CHECK(out.size() == 3);
        check_runs(in, out, 8 * MiB);
    }
    {   // (16 MiB pieces: one a piece; two that meet, two infos)
        const Binds b{{0, 32 * MiB, 0, 0, 0}};
        const Infos in{{3, 1, b.data()}};
        Binds cb; Infos out;
        sparse_unbind_cut::cut(in, 16 * MiB, cb, out);
        CHECK(out.size() == 2 && out[0].pBinds[0].size == 16 * MiB && out[1].pBinds[0].resourceOffset == 16 * MiB);
        check_runs(in, out, 16 * MiB);
    }
    {   // (unbinds that do not meet, and a bind with memory between: one info, in order, as they were)
        const Binds b{{0, 2 * MiB, 0, 0, 0}, {4 * MiB, 2 * MiB, 0x55, 0, 0}, {6 * MiB, 2 * MiB, 0, 0, 0}, {10 * MiB, 6 * MiB, 0, 0, 0}};
        const Infos in{{5, (uint32_t)b.size(), b.data()}, {6, 1, b.data() + 3}};
        Binds cb; Infos out;
        sparse_unbind_cut::cut(in, 2 * MiB, cb, out);
        CHECK(out.size() == 2 && out[0].buffer == 5 && out[0].bindCount == 4 && out[1].buffer == 6 && out[1].bindCount == 1);
        CHECK(out[0].pBinds[1].memory == 0x55 && out[0].pBinds[1].resourceOffset == 4 * MiB);
        for (int k = 0; k < 4; k++) CHECK(out[0].pBinds[k].resourceOffset == b[k].resourceOffset && out[0].pBinds[k].size == b[k].size);
        check_runs(in, out, 8 * MiB);
    }
    {   // (two meeting unbinds of 6 MiB each: 12 MiB together, two infos; of 4 MiB each, one)
        const Binds b{{0, 6 * MiB, 0, 0, 0}, {6 * MiB, 6 * MiB, 0, 0, 0}};
        const Infos in{{1, 2, b.data()}};
        Binds cb; Infos out;
        sparse_unbind_cut::cut(in, 2 * MiB, cb, out);
        CHECK(out.size() == 2);
        check_runs(in, out, 8 * MiB);
        const Binds c{{0, 4 * MiB, 0, 0, 0}, {4 * MiB, 4 * MiB, 0, 0, 0}};
        const Infos in2{{1, 2, c.data()}};
        sparse_unbind_cut::cut(in2, 2 * MiB, cb, out);
        CHECK(out.size() == 1 && out[0].bindCount == 2);
    }
    std::printf("PASS: RADV's unbinds cut at 8 MiB on the pieces' edges, a meeting piece in an info of its own\n");
    return 0;
}
"""


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    a = p.parse_args()
    memory = (ROOT / "gpu" / "vk" / "vk_memory.cpp").read_text(encoding="utf-8")
    if "sparse_unbind_cut::cut(given" not in memory or "dev.driver_id == VK_DRIVER_ID_MESA_RADV" not in memory:
        raise SystemExit("FAIL: vk_memory.cpp sparse_unbind does not cut RADV's unbinds (sparse_unbind_cut.h)")
    with tempfile.TemporaryDirectory(prefix="sparse-unbind-cut-") as tmp:
        cpp = Path(tmp) / "cut.cpp"
        exe = Path(tmp) / ("cut" + (".exe" if os.name == "nt" else ""))
        cpp.write_text(FIXTURE, encoding="utf-8")
        subprocess.run([a.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "gpu" / "vk"), str(cpp), "-o",
                        str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
