"""The Frame generation rows' restart rule and HDR help sentence (gpu/vk/merged_rows.h fg_restart_value, fg_hdr_note), as plain
functions with their tables, and the wiring in gpu/vk/vk_menu.cpp read as text: menu_init feeds each saved key line to
fg_file_line and takes fg_file_pick after migrate, restart_value_of asks fg_restart_value for the two rows, and the help lines
take the sentence from fg_hdr_note. Each text check is run on a copy with the call taken out, which must fail.

python -I -B tests/test_framegen_help_restart.py [--cxx g++]
"""
import argparse
import re
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "g++"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"

FIXTURE = r"""
#include <cstdio>
#include "@ROOT@/gpu/vk/merged_rows.h"

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); return 1; } } while (0)
using namespace mkwvk::merged_rows;

/* the state the menu asks about at close: DLSS or not, and its multiplier. Asked when the menu opens and when it closes */
static bool asks(bool windows, Method m0, int x0, Method m1, int x1) {
    return fg_restart_value(windows, m0, x0) != fg_restart_value(windows, m1, x1);
}

int main() {
    const Method all[] = {FGM_OFF, FGM_TRIFORCE, FGM_FSR3, FGM_FSR4, FGM_DLSS};
    /* Linux: never, whatever changes */
    for (Method a : all) for (Method b : all) for (int x = 1; x <= 8; x++) for (int y = 1; y <= 8; y++)
        CHECK(!asks(false, a, x, b, y));
    /* Windows: only the DLSS state (is it DLSS, and its multiplier) */
    for (Method a : all) for (Method b : all) for (int x = 1; x <= 8; x++) for (int y = 1; y <= 8; y++) {
        const bool dlss_a = a == FGM_DLSS, dlss_b = b == FGM_DLSS;
        const int ca = dlss_a ? (x < 2 ? 2 : x > 4 ? 4 : x) : 0, cb = dlss_b ? (y < 2 ? 2 : y > 4 ? 4 : y) : 0;
        CHECK(asks(true, a, x, b, y) == (ca != cb));
    }
    /* the table, by name */
    CHECK(!asks(true, FGM_OFF, 1, FGM_TRIFORCE, 6));        /* Triforce never asks */
    CHECK(!asks(true, FGM_TRIFORCE, 6, FGM_FSR3, 3));       /* FSR 3.1 never asks */
    CHECK(!asks(true, FGM_FSR3, 2, FGM_FSR4, 2));           /* FSR 4 never asks */
    CHECK(!asks(true, FGM_TRIFORCE, 2, FGM_TRIFORCE, 7));   /* a multiplier alone, not DLSS: nothing */
    CHECK(asks(true, FGM_OFF, 1, FGM_DLSS, 2));             /* DLSS on */
    CHECK(asks(true, FGM_DLSS, 2, FGM_FSR3, 2));            /* DLSS off */
    CHECK(asks(true, FGM_DLSS, 2, FGM_DLSS, 3));            /* its multiplier */
    CHECK(!asks(true, FGM_DLSS, 2, FGM_DLSS, 2));           /* changed back: nothing */
    CHECK(!asks(true, FGM_DLSS, 1, FGM_DLSS, 2));           /* Auto is 2x with DLSS */
    CHECK(!asks(true, FGM_DLSS, 4, FGM_DLSS, 8));           /* above the most: the most */
    CHECK(fg_restart_value(true, FGM_DLSS, 3) != fg_restart_value(true, FGM_OFF, 3));
    CHECK(fg_restart_value(true, FGM_OFF, 3) == 0 && fg_restart_value(false, FGM_DLSS, 3) == 0);
    /* a step out and back (Triforce 6x -> DLSS 4x -> Triforce 6x) ends where it began */
    CHECK(!asks(true, FGM_TRIFORCE, 6, FGM_TRIFORCE, 6));

    /* the HDR sentence: method x native output (HDR Native on an HDR screen) x RenoDX scene */
    for (int native = 0; native <= 1; native++) for (int reno = 0; reno <= 1; reno++) for (Method m : all) {
        const HdrNote n = fg_hdr_note(m, native != 0, reno != 0);
        if (m == FGM_FSR3) CHECK(n == (native ? HDRNOTE_PAUSED : HDRNOTE_NONE));
        else if (m == FGM_FSR4) CHECK(n == (reno ? HDRNOTE_RESTART : native ? HDRNOTE_PAUSED : HDRNOTE_NONE));
        else CHECK(n == HDRNOTE_NONE);   /* Off, Triforce, DLSS: no sentence (DLSS on Linux: left for its own slice) */
    }
    CHECK(fg_hdr_note(FGM_FSR3, false, false) == HDRNOTE_NONE);    /* FSR 3.1, Native row on an SDR screen (not native output): nothing */
    CHECK(fg_hdr_note(FGM_FSR3, true, false) == HDRNOTE_PAUSED);   /* FSR 3.1, Native on an HDR screen: paused */
    CHECK(fg_hdr_note(FGM_FSR4, true, true) == HDRNOTE_RESTART);   /* RenoDX's scene: after a restart */
    CHECK(fg_hdr_note(FGM_FSR4, false, true) == HDRNOTE_RESTART);
    CHECK(fg_hdr_note(FGM_FSR4, true, false) == HDRNOTE_PAUSED);
    std::puts("PASS: frame generation restart decision and HDR sentence tables");
    return 0;
}
"""


def block(text, at):
    depth, i = 0, text.index("{", at)
    for j in range(i, len(text)):
        depth += text[j] == "{"
        depth -= text[j] == "}"
        if depth == 0:
            return text[at:j + 1]
    raise SystemExit("FAIL: no end for the block at %d" % at)


def definition(text, head):
    found = re.search(re.escape(head) + r"\([^;{]*\)\s*\{", text)
    if not found:
        raise SystemExit("FAIL: no definition of " + head)
    return block(text, found.start())


def wiring_problems(menu):
    """What is wrong with how vk_menu.cpp reads the file and decides the restart and the sentences; [] when nothing."""
    bad = []
    init = definition(menu, "void menu_init")
    feed = init.find("merged_rows::fg_file_line(fgfile, line,")
    migrate = init.find("merged_rows::migrate(")
    pick = init.find("merged_rows::fg_file_pick(fgfile)")
    if feed < 0 or init.count("fg_file_line(") != 1 or "ini_key" not in init[:feed] or feed > migrate:
        bad.append("menu_init does not feed each key line it reads to fg_file_line")
    if pick < 0 or migrate < 0 or pick < migrate:
        bad.append("menu_init does not take fg_file_pick after migrate")
    restart = definition(menu, "int restart_value_of")
    if "mr7::fg_restart_row_value(" not in restart or "&merged.fg_method" not in restart or "&merged.fg_mult" not in restart:
        bad.append("restart_value_of does not ask fg_restart_row_value for the two frame generation rows")
    # which system the rule is asked for: true under _WIN32, false otherwise, and that value is what reaches the rule
    if not re.search(r"#ifdef _WIN32\s*constexpr bool windows = true;\s*#else\s*constexpr bool windows = false;\s*#endif", restart):
        bad.append("restart_value_of does not pick windows = true under _WIN32 and false otherwise")
    if "mr7::fg_restart_row_value(windows," not in restart:
        bad.append("restart_value_of does not hand its windows constant to fg_restart_row_value")
    # the whole call, each argument in its place: the row asked (the multiplier's, not the method's), the shown values, and whether the row has
    # a start recorded with that start (the names: only the row that changed)
    flat = " ".join(restart.split())
    call = ("const int slot = restart_slot_of(r); return mr7::fg_restart_row_value(windows, r.value == &merged.fg_mult, "
            "(mr7::Method)merged.fg_method, merged.fg_mult, slot >= 0, slot >= 0 ? restart_state.start[slot] : 0);")
    if call not in flat:
        bad.append("restart_value_of does not hand fg_restart_row_value the multiplier row test, the shown values and the row's start")
    if "opts.dlssg" in restart:
        bad.append("restart_value_of reads opts.dlssg for a row")
    for head in ("const char* hn_fg_by", "const char* hn_framegen_fsr4"):
        if "fg_hdr_note(" not in definition(menu, head):
            bad.append(head.split()[-1] + " does not take its HDR sentence from fg_hdr_note")
        if "opts.hdr" in definition(menu, head):
            bad.append(head.split()[-1] + " reads the HDR row, not the run-time condition")
    by = definition(menu, "const char* hn_fg_by")
    if "2x" in by:
        bad.append("FSR 3.1's help names 2x")
    return bad


def source_checks():
    menu = (VK / "vk_menu.cpp").read_text(encoding="utf-8")
    problems = wiring_problems(menu)
    if problems:
        raise SystemExit("FAIL: " + "; ".join(problems))
    # the multiplier row's help: what it means, Auto, the refresh rate, wasted frames
    row = menu[menu.index('"Frame generation multiplier", &merged.fg_mult'):]
    row = row[:row.index("hn_fg_mult")]
    for word in ("Auto", "refresh", "wastes"):
        if word not in row:
            raise SystemExit("FAIL: the multiplier row's help does not say " + word)
    # the guards bite: each wiring check must fail on a copy with its call taken out
    for old, new in (("merged_rows::fg_file_line(fgfile, line, atoi(eq + 1));", ""),
                     ("merged_rows::fg_file_pick(fgfile)", "merged_rows::FgPick{}"),
                     ("mr7::fg_restart_row_value(", "mr7::other_value("),
                     ("fg_hdr_note(", "other_note("),
                     ("constexpr bool windows = true;", "constexpr bool windows = false;"),
                     ("constexpr bool windows = false;", "constexpr bool windows = true;"),
                     ("mr7::fg_restart_row_value(windows,", "mr7::fg_restart_row_value(false,"),
                     ("r.value == &merged.fg_mult, (mr7::Method)", "r.value == &merged.fg_method, (mr7::Method)"),
                     ("merged.fg_mult, slot >= 0,", "merged.fg_mult, false,"),
                     ("merged.fg_mult, slot >= 0,", "merged.fg_mult, true,"),
                     ("restart_state.start[slot] : 0", "0 : 0"),
                     ("(mr7::Method)merged.fg_method, merged.fg_mult,", "(mr7::Method)merged.fg_method, opts.fg_mult,")):
        if old not in menu:
            raise SystemExit("FAIL: the text %r is not in vk_menu.cpp, the negative case is stale" % old)
        if not wiring_problems(menu.replace(old, new)):
            raise SystemExit("FAIL: the wiring check does not notice %r taken out" % old)
    pick_first = menu.replace("merged_rows::fg_file_pick(fgfile);", "merged_rows::fg_file_pick(fgfile);", 1)
    assert pick_first == menu
    print("PASS: menu_init, restart_value_of and the help lines are wired to the rules, and the checks bite")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="framegen-help-restart-") as tmp:
        tmp = Path(tmp)
        src, exe = tmp / "rules.cpp", tmp / "rules.exe"
        src.write_text(FIXTURE.replace("@ROOT@", ROOT.as_posix()), encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    source_checks()


if __name__ == "__main__":
    main()
