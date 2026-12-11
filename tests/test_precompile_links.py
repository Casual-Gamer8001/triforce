"""The noted graphics pipelines left to play's links, RX_VK_PRECOMPILE_GRAPHICS=links (gpu/vk/precompile_links.h).

The precompile builds every graphics pipeline the play notes name as a whole pipeline before the title; on the start after
an update every one is compiled again (27 to 35 minutes on an RX 6800 XT). Play already links a pipeline no start built from
its stage libraries at its first draw and builds it whole behind the game, so with RX_VK_PRECOMPILE_GRAPHICS=links the
precompile leaves them to that.

What must hold: the rule (compiled and run here, no game or GPU): unset and anything but "links" is whole; links leaves the
graphics pipelines only where the graphics pipeline libraries are in use. And the sources: precompile_run asks the rule once
the notes are final (after the depth-only notes' own test) and before the workers' list is made from them, clears the notes
and the keys the record would take, and then writes no mark that the notes are in the caches; the compute and mesh fallback
programs are not touched; the switch is in docs/development.md.

python -I -B tests/test_precompile_links.py [--cxx g++]
"""
import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]

PROGRAM = r"""
#include "precompile_links.h"
#include <cstdio>
using namespace precompile_links;
static int failed = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); failed++; } } while (0)
int main() {
    CHECK(mode(nullptr) == Mode::Whole);
    CHECK(mode("links") == Mode::Links);
    CHECK(mode("whole") == Mode::Whole && mode("") == Mode::Whole && mode("Links") == Mode::Whole && mode("1") == Mode::Whole);
    CHECK(builds_graphics(Mode::Whole, true) && builds_graphics(Mode::Whole, false));
    CHECK(!builds_graphics(Mode::Links, true));     // (play links them)
    CHECK(builds_graphics(Mode::Links, false));     // (no libraries: a first draw would compile the whole pipeline)
    static_assert(builds_graphics(Mode::Whole, true), "constexpr");
    if (failed) return 1;
    std::printf("precompile_links: all checks passed\n");
    return 0;
}
"""


def need(where, text, needles):
    for needle in needles:
        if needle not in text:
            raise SystemExit(where + " no longer has: " + needle)


def check_source():
    draw = (ROOT / "gpu/vk/vk_draw.cpp").read_text(encoding="utf-8")
    need("vk_draw.cpp", draw, ['#include "precompile_links.h"',
                               'precompile_links::mode(getenv("RX_VK_PRECOMPILE_GRAPHICS"))'])
    start = draw.index("void precompile_run(void (*progress)(size_t done, size_t total)) {")
    run = draw[start:draw.index("\n}\n", start)]
    rule = "const bool graphics_left = !precompile_links::builds_graphics(precompile_graphics_mode(), gpl_wanted());"
    clear = "notes.clear(), building.clear();"
    need("vk_draw.cpp precompile_run", run, [rule, clear])
    if run.count(rule) != 1:
        raise SystemExit("vk_draw.cpp precompile_run asks the rule more than once")
    at = run.index(rule)
    # (after the notes are final: the record's erase, the building list and the depth-only notes' own test before it)
    for before in ("std::vector<uint64_t> building;", "depth-only pipelines of programs without the shading rate"):
        if run.index(before) > at:
            raise SystemExit("vk_draw.cpp precompile_run asks the rule before: " + before)
    # (and before the notes are counted and handed to the workers)
    for after in ("const size_t total = notes.size() + computes.size() + fallbacks.size();",
                  "pre->notes = std::move(notes)"):
        if run.index(after) < at:
            raise SystemExit("vk_draw.cpp precompile_run asks the rule after: " + after)
    if run.index(clear) < at:
        raise SystemExit("vk_draw.cpp precompile_run clears the notes before it asks the rule")
    block = run[at:run.index("const double read_ms", at)]
    for untouched in ("computes", "fallbacks"):
        if untouched in block:
            raise SystemExit("vk_draw.cpp precompile_run: the rule's block touches the " + untouched)
    write = run.index("precompile_covered_write(noted_n);")
    if "!graphics_left" not in run[run.rindex("if (", 0, write):write]:
        raise SystemExit("vk_draw.cpp precompile_run writes the notes' mark though it left the graphics pipelines")
    need("docs/development.md", (ROOT / "docs/development.md").read_text(encoding="utf-8"),
         ["`RX_VK_PRECOMPILE_GRAPHICS=links` or `whole`"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    check_source()
    with tempfile.TemporaryDirectory(prefix="precompile-links-") as tmp:
        src = Path(tmp) / "precompile_links_test.cpp"
        src.write_text(PROGRAM, encoding="utf-8")
        exe = Path(tmp) / ("precompile-links.exe" if sys.platform == "win32" else "precompile-links")
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-I" + str(ROOT / "gpu/vk"), str(src), "-o",
                        str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print("PASS: the noted graphics pipelines left to play's links with RX_VK_PRECOMPILE_GRAPHICS=links")


if __name__ == "__main__":
    main()
