"""The late pages' second copy held back (gpu/vk/late_gpu_hold.h; no game, no GPU).

(Triforce, 12-10.) RX_VK_LATE_GPU (on by default as 2) lets a capture take a late page without waiting and puts the GPU's
results into it on the GPU afterwards. Extra GPU work in a frame makes that copy land after the game's read: frame generation's
made frames (12-05, the lighting flips at Death Mountain Trail) and the ray tracing parts' passes (12-10, OoT's hemisphere ambient
running away to white). While either runs, the CPU waits for the late pages as RX_VK_LATE_GPU=0 does; RX_VK_LATE_GPU_FG=1 and
RX_VK_LATE_GPU_RT=1 keep the copy.

Compiles a driver against the header and checks:
  the switch    unset, empty and 0 keep nothing; 1 and other non-zero numbers keep the copy;
  the rule      every combination of frame generation, a ray tracing part and the two switches: held exactly when one of them runs
                and its own switch does not keep the copy, with the reason's bit; with neither running, never held (a player with
                no part on and no frame generation is not changed by any switch);
And reads vk_memory.cpp: late_gpu_held decides through the header with frame generation's three sources and rt::mode(), each
switch read once; late_gpu_on and late_gpu_ranges still ask late_gpu_held; the switches table has both rows.

    python -I -B tests/test_late_gpu_hold.py [--cxx clang++]
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
RUN_ALL_ARGS = ["--cxx", "{cxx}"]

DRIVER = r'''
#include "late_gpu_hold.h"
#include <cstdio>

namespace lg = mkwvk::late_gpu_hold;
static int checks, fails;
#define CHECK(what, cond) do { checks++; if (!(cond)) fails++, printf("FAIL %s (line %d)\n", what, __LINE__); } while (0)

int main() {
    // the switch
    CHECK("unset keeps nothing", !lg::keep(nullptr));
    CHECK("empty keeps nothing", !lg::keep(""));
    CHECK("0 keeps nothing", !lg::keep("0"));
    CHECK("1 keeps", lg::keep("1"));
    CHECK("2 keeps", lg::keep("2"));
    // the rule, every combination
    for (int m = 0; m < 16; m++) {
        const bool fg = m & 1, keep_fg = m & 2, rt = m & 4, keep_rt = m & 8;
        const unsigned w = lg::why(fg, keep_fg, rt, keep_rt);
        const unsigned want = (fg && !keep_fg ? lg::kFrameGeneration : 0u) | (rt && !keep_rt ? lg::kRayTracing : 0u);
        CHECK("the reason's bits", w == want);
        if (!fg && !rt) CHECK("neither running: never held, whatever the switches", w == 0);
        if (rt && !keep_rt) CHECK("a ray tracing part on: held", (w & lg::kRayTracing) != 0);
        if (fg && !keep_fg) CHECK("frame generation: held", (w & lg::kFrameGeneration) != 0);
        if (rt && keep_rt && !(fg && !keep_fg)) CHECK("RX_VK_LATE_GPU_RT=1 keeps the copy with a part on", w == 0);
    }
    CHECK("the bits are distinct", lg::kFrameGeneration != lg::kRayTracing && (lg::kFrameGeneration & lg::kRayTracing) == 0);
    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
'''

failures = []


def check(cond, what):
    if not cond:
        failures.append(what)
        print("FAIL", what)


def function(text, head):
    at = text.index(head)
    return text[at:text.index("\n}\n", at)]


def check_source():
    mem = (ROOT / "gpu/vk/vk_memory.cpp").read_text(encoding="utf-8")
    check('#include "late_gpu_hold.h"' in mem, "vk_memory.cpp does not include late_gpu_hold.h")
    check("namespace rt { int mode(); }" in mem, "vk_memory.cpp does not declare rt::mode")
    held = function(mem, "bool late_gpu_held() {")
    check('static const bool keep_fg = late_gpu_hold::keep(getenv("RX_VK_LATE_GPU_FG")), '
          'keep_rt = late_gpu_hold::keep(getenv("RX_VK_LATE_GPU_RT"));' in held,
          "the two switches are not read once through the header")
    check("late_gpu_hold::why(framegen_on() || dlssg::active() || fsr4fg::frames_wanted(), keep_fg, rt::mode() != 0, keep_rt)" in held,
          "late_gpu_held does not decide through the header with frame generation's three sources and the ray tracing parts")
    check(held.count("return ") == 1 and "return why != 0;" in held, "late_gpu_held has another way to answer")
    check("bool late_gpu_on() { return late_gpu_mode() != 0 && !late_gpu_held(); }" in mem, "late_gpu_on does not ask late_gpu_held")
    check("bool late_gpu_ranges() { return (late_gpu_mode() == 2 || late_gpu_mode() == 3) && !late_gpu_held(); }" in mem,
          "late_gpu_ranges does not ask late_gpu_held")
    dev = (ROOT / "docs/development.md").read_text(encoding="utf-8")
    for name in ("RX_VK_LATE_GPU_FG=1", "RX_VK_LATE_GPU_RT=1"):
        row = [line for line in dev.splitlines() if line.startswith("| `%s` |" % name)]
        check(len(row) == 1, "docs/development.md: the switches table does not have %s's row" % name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="clang++")
    args = parser.parse_args()
    check_source()
    with tempfile.TemporaryDirectory(prefix="late-gpu-hold-") as tmp:
        src = Path(tmp) / "driver.cpp"
        src.write_text(DRIVER, encoding="utf-8")
        exe = Path(tmp) / "driver.exe"
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "gpu/vk"), str(src), "-o", str(exe)],
                       check=True)
        out = subprocess.run([str(exe)], capture_output=True, text=True)
        print(out.stdout, end="")
        check(out.returncode == 0, "the header's checks failed")
    if failures:
        raise SystemExit("FAIL: %d checks" % len(failures))
    print("PASS: the late pages' second copy held with frame generation or a ray tracing part on, and only then")


if __name__ == "__main__":
    main()
