"""RX_VK_MIRROR_SMALL (gpu/vk/mirror_small.h): few pool mirrors on AMD's own Windows driver on a GCN 1 to 4 GPU, whose driver
stopped the PC paging mirrors in. The rule on made-up devices (the RX 400 and 500 ids, the RX 580 2048SP's 0x6FDF, Fiji; not
on Linux, not under RADV or another make, not Vega, RDNA or TeraScale; the switch both ways), and the source: the budget is
256 MB where RX_VK_MIRROR_MB does not set it, and RX_VK_MIRROR_TIGHT's rule is on with it. No game, no GPU.

python -I -B tests/test_mirror_small.py [--cxx clang++]
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r"""
#include "mirror_small.h"
#include <cstdio>
#include <initializer_list>
#include <cstdlib>
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
using mkwvk::mirror_small::choose;
using mkwvk::mirror_small::amd_gcn_id;
int main() {
    // (GCN 1 to 4 by PCI id)
    for (unsigned id : {0x6600u, 0x6613u, 0x665Fu, 0x67DFu, 0x67EFu, 0x67FFu, 0x6798u, 0x67B1u, 0x6810u, 0x683Fu, 0x6938u,
                        0x694Cu, 0x6987u, 0x699Fu, 0x6FDFu, 0x7300u})
        CHECK(amd_gcn_id(id));
    // (TeraScale, Vega, RDNA 1 to 4, and the APUs' ids: not)
    for (unsigned id : {0x6700u, 0x6779u, 0x6840u, 0x6880u, 0x68FFu, 0x6860u, 0x687Fu, 0x69AFu, 0x66AFu, 0x15D8u, 0x1636u,
                        0x731Fu, 0x73BFu, 0x73DFu, 0x744Cu, 0x7480u, 0x7550u, 0x163Fu, 0x1681u, 0x15BFu, 0x6950u})
        CHECK(!amd_gcn_id(id));
    // (unset: AMD's own driver on Windows on a GCN id only)
    CHECK(choose(nullptr, true, true, 0x1002, 0x67DF).on);       // (RX 580)
    CHECK(choose("", true, true, 0x1002, 0x6FDF).on);            // (RX 580 2048SP; empty is unset)
    CHECK(!choose(nullptr, false, true, 0x1002, 0x67DF).on);     // (not Windows)
    CHECK(!choose(nullptr, true, false, 0x1002, 0x67DF).on);     // (RADV or another driver)
    CHECK(!choose(nullptr, true, true, 0x10DE, 0x67DF).on);      // (another make)
    CHECK(!choose(nullptr, true, true, 0x1002, 0x687F).on);      // (Vega)
    CHECK(!choose(nullptr, true, true, 0x1002, 0x73BF).on);      // (RDNA 2)
    // (the switch either way, on any card)
    CHECK(!choose("0", true, true, 0x1002, 0x67DF).on);
    CHECK(choose("1", false, false, 0x10DE, 0x2684).on);
    CHECK(mkwvk::mirror_small::kBudgetBytes == 256ull << 20 && mkwvk::mirror_small::kTightPct == 90);
    std::printf("PASS: few pool mirrors on AMD's Windows driver on GCN 1 to 4 alone, the switch either way\n");
}
"""


def check_source():
    mem = (ROOT / "gpu/vk/vk_memory.cpp").read_text(encoding="utf-8")
    budget = mem[mem.index("uint64_t mirror_budget() {"):]
    budget = budget[:budget.index("\n}\n")]
    at_mb, at_small = budget.find('getenv("RX_VK_MIRROR_MB")'), budget.find("if (mirror_small_on())")
    if at_mb < 0 or at_small < 0 or at_small < at_mb or "return mirror_small::kBudgetBytes;" not in budget:
        raise SystemExit("mirror_budget does not take 256 MB with RX_VK_MIRROR_SMALL where RX_VK_MIRROR_MB does not set it")
    if 'static const bool tight_rule = getenv("RX_VK_MIRROR_TIGHT") != nullptr || mirror_small_on();' not in mem:
        raise SystemExit("RX_VK_MIRROR_TIGHT's rule is not on with RX_VK_MIRROR_SMALL")
    if "mirror_small::choose(getenv(\"RX_VK_MIRROR_SMALL\")" not in mem or "dev.driver_id == VK_DRIVER_ID_AMD_PROPRIETARY" not in mem:
        raise SystemExit("mirror_small_on does not ask mirror_small.h's rule with the device's driver")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    a = p.parse_args()
    check_source()
    with tempfile.TemporaryDirectory(prefix="mirror-small-") as tmp:
        cpp, exe = Path(tmp) / "fixture.cpp", Path(tmp) / "fixture.exe"
        cpp.write_text(FIXTURE, encoding="utf-8")
        subprocess.run([a.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-I" + str(ROOT / "gpu/vk"), str(cpp), "-o", str(exe)],
                       check=True)
        subprocess.run([str(exe)], check=True, timeout=60)


if __name__ == "__main__":
    main()
