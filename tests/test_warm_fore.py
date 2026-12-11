"""The driver's part of the shader preparation builds the noted programs' libraries first, and the rest behind the game.

The pass before the title (gpu/vk/vk_draw.cpp warm_libraries) built the two stage libraries of every kept program variant:
about 88,000 libraries of about 42,500 programs, of which the pipeline notes name about 22%. On AMD's Windows driver that
pass is most of an update's 1.5 to 2 hours. Now, where gpu/vk/warm_fore.h's rule says so, the pass builds the noted
programs, records the rest in <prepared>.rest, and a builder on idle threads (warm_rest_background) builds it while the frame
shown is a light one; the start's library check samples only what is built.

What must hold: warm_fore.h's rules and record (compiled and run here, no game or GPU): RX_VK_WARM_REST over the default
(idle on AMD's drivers but RADV and on Compile shaders Most, all elsewhere); the noted ones before the title unless too few
are noted; the record read for its own stamp only, its cursor written over it, the whole rest left out of the sample until
it is all built; the cursor moves over a run built whole only. And the sources: warm_libraries splits the keys right after
it puts the noted ones first, before it counts the pass; lib_check_sample leaves the rest out before it picks its spots;
the builder rests in play and while the RAM is low, has its own journal and puts what a dead start had in hand on the part's
skip list, builds the libraries as warm_libraries does, and the window's close clears its journal; the switch is in
docs/development.md.

python -I -B tests/test_warm_fore.py [--cxx g++]
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]


def need(where, text, needles):
    for needle in needles:
        if needle not in text:
            raise SystemExit(where + " no longer has: " + needle)


def body(text, head):
    start = text.index(head)
    return text[start:text.index("\n}\n", start)]


def check_source():
    vk = ROOT / "gpu/vk"
    draw = (vk / "vk_draw.cpp").read_text(encoding="utf-8")
    need("vk_draw.cpp", draw, ['#include "warm_fore.h"'])
    warm = body(draw, "bool warm_libraries(void (*progress)(size_t done, size_t total)) {")
    split = warm.index("warm_rest_split(keys, noted);")
    if not warm.index("std::stable_partition(keys.begin(), keys.end()") < split < warm.index("const size_t total = loaded.size() + keys.size();"):
        raise SystemExit("vk_draw.cpp: warm_libraries splits the rest off before the noted ones are first, or after it counts")
    rule = body(draw, "void warm_rest_split(std::vector<uint64_t>& keys, size_t named) {")
    need("vk_draw.cpp: warm_rest_split()", rule, ["warm_fore::fore(named, keys.size(), r)", "remove(path.c_str());",
                                                  "warm_fore::record_write(path, warm_rest_stamp(), rest)", "keys.resize(fore);"])
    if rule.index("warm_fore::record_write(") > rule.index("keys.resize(fore);"):
        raise SystemExit("vk_draw.cpp: warm_rest_split leaves the rest out before its record is written")
    sample = body(draw, "lib_check::Tally lib_check_sample(double* ms) {")
    if not sample.index("warm_rest_unsampled(keys);") < sample.index("lib_check::spots(keys.size()"):
        raise SystemExit("vk_draw.cpp: lib_check_sample picks its spots before the rest is left out")
    unsampled = body(draw, "void warm_rest_unsampled(std::vector<uint64_t>& keys) {")
    need("vk_draw.cpp: warm_rest_unsampled()", unsampled, ["warm_rest_mode() == warm_fore::Rest::All",
                                                           "warm_fore::record_read(warm_rest_path(), warm_rest_stamp(), &rec)"])
    mode = body(draw, "warm_fore::Rest warm_rest_mode() {")
    need("vk_draw.cpp: warm_rest_mode()", mode, ['getenv("RX_VK_WARM_REST")', "dev.driver_id != VK_DRIVER_ID_MESA_RADV",
                                                 "compile_level_now() == compile_level::kMost"])
    bg = body(draw, "void warm_rest_background() {")
    need("vk_draw.cpp: warm_rest_background()", bg,
         ["warm_rest_mode() != warm_fore::Rest::Idle", 'getenv("HOOKSHOT_PREPARE_ONLY")', "pf.warmed != warmed",
          "gpl_rules::journal_left(journal, warmed)", "gpl_rules::skip_add(skip_path, warmed, left.in_hand)",
          "gpl_rules::goes_on(left)", "bg_game_in_play() || memory_ram_low()", "THREAD_PRIORITY_IDLE",
          "gpl_skipped(p)", "const gpl_rules::Journal::Compiling compiling(warm_rest_journal);",
          "build_graphics(p, *blank, at, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, part)", "rate_targets()",
          "warm_fore::cursor_after(built, cursor)", "warm_fore::cursor_write(path,"])
    # (a program cut short by the close is not counted as built)
    loop = bg[bg.index("program_cache_borrow(rec.keys[i]"):]
    if not loop.index("if (halted()) return;   // (cut short") < loop.index("built[i] = true;"):
        raise SystemExit("vk_draw.cpp: the rest's builder counts a program the close cut short as built")
    need("vk_draw.cpp: predict_background()", body(draw, "void predict_background() {"), ["warm_rest_background();"])
    close = body(draw, "void warm_rest_close() {")
    need("vk_draw.cpp: warm_rest_close()", close, ["warm_rest_halt = true;", "warm_rest_journal.close();",
                                                   "remove(warm_rest_journal_path().c_str());"])
    main = (vk / "vk_main.cpp").read_text(encoding="utf-8")
    need("vk_main.cpp: mkwvk_close_asked()", body(main, "void mkwvk_close_asked(void) {"), ["warm_rest_close();"])
    need("docs/development.md", (ROOT / "docs/development.md").read_text(encoding="utf-8"), ["`RX_VK_WARM_REST=all`, `idle` or `off`"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    check_source()
    with tempfile.TemporaryDirectory(prefix="warm-fore-") as tmp:
        exe = Path(tmp) / "warm-fore"
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror",
                        str(ROOT / "tests/test_warm_fore.cpp"), "-o", str(exe)], check=True)
        subprocess.run([str(exe), tmp], check=True)


if __name__ == "__main__":
    main()
