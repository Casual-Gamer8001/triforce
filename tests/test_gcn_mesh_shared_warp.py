"""The mesh fallback's warps in workgroup memory by default (gpu/vk/vk_coopmat.cpp shared_warp_wanted): Mesa's Intel driver,
and AMD's Windows driver on GCN (RX 400/500, Vega: 64 lanes only, compute not pinned to 32), where the 64-lane emulation of
NVN's 32-lane warp took minutes a stage to compile and drew specks. RDNA on the same driver, RADV, NVIDIA and AMD's driver
off Windows keep the subgroup; RX_VK_MESH_SHARED_WARP still decides when set. And coopmat_init asks it with the device's facts.

python -I -B tests/test_gcn_mesh_shared_warp.py [--cxx clang++]
"""
import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
from srccut import block  # noqa: E402

FIXTURE = r'''
#include <cstdint>
#include <cstdio>
typedef enum VkDriverId { VK_DRIVER_ID_AMD_PROPRIETARY = 1, VK_DRIVER_ID_AMD_OPEN_SOURCE = 2, VK_DRIVER_ID_MESA_RADV = 3,
                          VK_DRIVER_ID_NVIDIA_PROPRIETARY = 4, VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS = 5,
                          VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA = 6 } VkDriverId;
typedef uint32_t VkShaderStageFlags;
enum { VK_SHADER_STAGE_VERTEX_BIT = 1, VK_SHADER_STAGE_FRAGMENT_BIT = 0x10, VK_SHADER_STAGE_COMPUTE_BIT = 0x20 };
@FN@
int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)
int main() {
    const VkShaderStageFlags all = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
    // GCN on AMD's Windows driver: 64 lanes only, nothing pinned
    CHECK(shared_warp_wanted(VK_DRIVER_ID_AMD_PROPRIETARY, 64, 0, true, nullptr));
    CHECK(shared_warp_wanted(VK_DRIVER_ID_AMD_PROPRIETARY, 64, 0, true, ""));
    CHECK(!shared_warp_wanted(VK_DRIVER_ID_AMD_PROPRIETARY, 64, 0, true, "0"));
    // RDNA on AMD's Windows driver: compute pinned to 32
    CHECK(!shared_warp_wanted(VK_DRIVER_ID_AMD_PROPRIETARY, 64, all, true, nullptr));
    CHECK(shared_warp_wanted(VK_DRIVER_ID_AMD_PROPRIETARY, 64, all, true, "1"));
    // AMD's driver off Windows, RADV on GCN, NVIDIA, Intel's Windows driver: the subgroup
    CHECK(!shared_warp_wanted(VK_DRIVER_ID_AMD_PROPRIETARY, 64, 0, false, nullptr));
    CHECK(!shared_warp_wanted(VK_DRIVER_ID_MESA_RADV, 64, 0, true, nullptr));
    CHECK(!shared_warp_wanted(VK_DRIVER_ID_MESA_RADV, 64, 0, false, nullptr));
    CHECK(!shared_warp_wanted(VK_DRIVER_ID_NVIDIA_PROPRIETARY, 32, all, true, nullptr));
    CHECK(!shared_warp_wanted(VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS, 32, all, true, nullptr));
    // Mesa's Intel driver, as before
    CHECK(shared_warp_wanted(VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA, 32, all, false, nullptr));
    CHECK(!shared_warp_wanted(VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA, 32, all, false, "0"));
    if (!failures) std::printf("shared warp defaults checked\n");
    return failures ? 1 : 0;
}
'''


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default=os.environ.get("CXX") or "clang++")
    a = p.parse_args()
    coopmat = (ROOT / "gpu" / "vk" / "vk_coopmat.cpp").read_text(encoding="utf-8")
    if "bool shared_warp_wanted(" not in coopmat:
        print("FAIL: vk_coopmat.cpp has no shared_warp_wanted: GCN on AMD's Windows driver takes the 64-lane warp emulation")
        return 1
    if "shared_warp_wanted(dev.driver_id, dev.subgroup_max, dev.sg32_stages, on_windows, std::getenv(\"RX_VK_MESH_SHARED_WARP\"))" \
            not in coopmat:
        print("FAIL: coopmat_init does not ask shared_warp_wanted with the device's facts")
        return 1
    text = FIXTURE.replace("@FN@", block(coopmat, "bool shared_warp_wanted("))
    with tempfile.TemporaryDirectory(prefix="gcn-shared-warp-") as tmp:
        src, exe = Path(tmp) / "check.cpp", Path(tmp) / "check.exe"
        src.write_text(text, encoding="utf-8")
        subprocess.run([a.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)], check=True, timeout=180)
        r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=20)
        sys.stdout.write(r.stdout)
        if r.returncode:
            print("FAIL: the shared warp's defaults")
            return 1
    print("PASS: the mesh fallback's warps in workgroup memory on Mesa's Intel driver and GCN on AMD's Windows driver only")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
