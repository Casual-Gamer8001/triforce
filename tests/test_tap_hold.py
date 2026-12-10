"""A quick press given to every read of one game frame (issue #10, "Quick button taps are sometimes not registered"): the
pads' polls note the buttons that go down; the game's first read of a frame takes those no frame's first read has seen,
and every read of that frame is given them. A press let go between two frames is down through the next one; one only a
later read of a frame saw is down on through the next; a release is never held back; a press the pads had while the game
read nothing for a while is dropped; a clock that stands while reads go on ends a hold soon, and gives nothing a read saw
(host/tap_hold.h; host/pad_sdl.c, host/nn_hid.c pads_read).

The rule is compiled as it is and run on authored polls and reads: 15 fps with two reads a frame, a held button, a press
only a frame's second read saw, a hitch, a load, a standing clock, and no clock. Read in the sources: where the polls note
the presses (SDL's and XInput's, under their locks), where pads_read applies the hold (after the pads are read, before the
menu's bits and the bindings), the game clock it goes by, and the switch.

python -I -B tests/test_tap_hold.py [--cc clang]
"""
import argparse
from pathlib import Path
import subprocess
import tempfile

RUN_ALL_ARGS = ["--cc", "gcc"]
ROOT = Path(__file__).resolve().parents[1]

RULE = r'''
#include "tap_hold.h"
#include <stdio.h>
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
#define MS(x) ((int64_t)(x) * 1000000LL)
static TapEdges pad;
static TapFrame frame = {-1.0, 0, 0, 0, {0}, {0}};
static uint64_t down_now;   /* (what the pads have down: the last poll's) */
static void poll(int t, uint64_t down) {
    down_now = down;
    tap_edges_poll(&pad, down, MS(t));
}
/* a read of the game's at game clock c and t ms, as host/nn_hid.c quick_press_hold does it: what the read is given */
static uint64_t game_read(double c, int t) {
    if (tap_frame_begins(&frame, c, MS(t)))
        tap_frame_take(&frame, c, MS(t), tap_edges_take(&pad, MS(t), tap_frame_seen(&frame, c)), down_now);
    return down_now | tap_frame_read(&frame, MS(t), down_now);
}
int main(void) {
    const uint64_t A = 1, B = 2;
    /* 15 fps, two reads a frame: a 30 ms tap between two frames is down through the next frame, once */
    CHECK(game_read(1.0, 0) == 0 && game_read(1.0, 4) == 0);
    poll(10, A), poll(40, 0);
    CHECK(game_read(5.0, 66) == A && game_read(5.0, 70) == A);
    CHECK(game_read(9.0, 133) == 0 && game_read(9.0, 137) == 0);
    /* held over frames: as the pads have it; let go, not held back */
    poll(140, B);
    CHECK(game_read(13.0, 200) == B && game_read(13.0, 204) == B);
    poll(230, 0);
    CHECK(game_read(17.0, 266) == 0 && game_read(17.0, 270) == 0);
    /* down at a frame's first read and let go before its second: down through that frame */
    poll(280, A);
    CHECK(game_read(21.0, 333) == A);
    poll(335, 0);
    CHECK(game_read(21.0, 337) == A);
    CHECK(game_read(25.0, 400) == 0);
    /* seen by a frame's second read alone: down on through the next frame (one press, from that read to the frame's end) */
    CHECK(game_read(29.0, 466) == 0);
    poll(467, B);
    CHECK(game_read(29.0, 470) == B);
    poll(480, 0);
    CHECK(game_read(33.0, 533) == B && game_read(33.0, 537) == B);
    CHECK(game_read(37.0, 600) == 0);
    /* pressed and let go between a frame's two reads: the next frame has it */
    CHECK(game_read(41.0, 666) == 0);
    poll(667, A), poll(669, 0);
    CHECK(game_read(41.0, 670) == 0);
    CHECK(game_read(45.0, 733) == A && game_read(45.0, 737) == A);
    CHECK(game_read(49.0, 800) == 0);
    /* two buttons tapped together between frames: both, once */
    poll(810, A | B), poll(830, 0);
    CHECK(game_read(53.0, 866) == (A | B) && game_read(53.0, 870) == (A | B));
    CHECK(game_read(57.0, 933) == 0);
    /* a hitch: a frame whose two reads are 400 ms apart keeps its hold to its end */
    poll(940, B), poll(960, 0);
    CHECK(game_read(61.0, 1000) == B && game_read(61.0, 1400) == B);
    CHECK(game_read(85.0, 1466) == 0);
    /* a press while the game read nothing for longer than TAP_STALE_NS (a load, the window behind another): dropped */
    poll(1500, A), poll(1530, 0);
    CHECK(game_read(150.0, 2600) == 0);
    /* a clock that stands while reads go on every 16 ms: a tap the reads saw is not given again at the standing take */
    CHECK(game_read(200.0, 3000) == 0);
    poll(3005, A);
    CHECK(game_read(200.0, 3016) == A);
    poll(3040, 0);
    CHECK(game_read(200.0, 3048) == 0 && game_read(200.0, 3064) == 0);
    CHECK(game_read(200.0, 3160) == 0);   /* (taken again: TAP_STANDING_READS reads and TAP_FRAME_MAX_NS; nothing new) */
    /* ... one no read saw comes at the next standing take and goes TAP_FRAME_MAX_NS later */
    poll(3170, B), poll(3172, 0);
    CHECK(game_read(200.0, 3176) == 0 && game_read(200.0, 3192) == 0 && game_read(200.0, 3208) == 0);
    CHECK(game_read(200.0, 3320) == B && game_read(200.0, 3336) == B);
    CHECK(game_read(200.0, 3352) == B && game_read(200.0, 3368) == B && game_read(200.0, 3384) == B);
    CHECK(game_read(200.0, 3480) == 0);
    /* no game clock: each read takes, so a tap between reads is given to the next read alone */
    poll(3500, A), poll(3510, 0);
    CHECK(game_read(-1.0, 3520) == A && game_read(-1.0, 3536) == 0);
    /* the log's count: the first at once, then what came since at most every TAP_SAY_NS (10 s) */
    TapCount n = {0, 0, 0};
    CHECK(tap_count(&n, 0, MS(100)) == 0);
    CHECK(tap_count(&n, A, MS(200)) == 1 && n.total == 1);
    CHECK(tap_count(&n, A | B, MS(300)) == 0 && n.total == 3);
    CHECK(tap_count(&n, 0, MS(5000)) == 0);
    CHECK(tap_count(&n, 0, MS(10200)) == 2 && n.total == 3);
    CHECK(tap_count(&n, 0, MS(30000)) == 0);
    /* the switch: off, on, or counted only */
    CHECK(tap_hold_off("0") && tap_hold_off("off") && tap_hold_off("no") && tap_hold_off("false"));
    CHECK(!tap_hold_off(NULL) && !tap_hold_off("1") && !tap_hold_off("") && !tap_hold_off("count"));
    CHECK(tap_hold_count_only("count") && !tap_hold_count_only(NULL) && !tap_hold_count_only("1"));
    printf(fails ? "%d FAILED\n" : "tap hold: all passed\n", fails);
    return fails != 0;
}
'''


def check(ok, why):
    if not ok:
        raise SystemExit("FAIL: " + why)


def block(text, marker):
    start = text.index(marker)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def ordered(text, parts, why):
    at = [text.find(p) for p in parts]
    check(-1 not in at, why + ": missing " + ", ".join(p for p, a in zip(parts, at) if a < 0))
    check(at == sorted(at), why)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="gcc")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="tap-hold-") as tmp:
        source, exe = Path(tmp) / "tap.c", Path(tmp) / "tap.exe"
        source.write_text(RULE, encoding="utf-8")
        build = subprocess.run([args.cc, "-Wall", "-Wextra", "-Werror", "-I" + str(ROOT / "host"), str(source), "-o", str(exe)],
                               capture_output=True, text=True)
        check(build.returncode == 0, "the rule does not compile:\n" + build.stderr)
        run = subprocess.run([str(exe)], capture_output=True, text=True)
        check(run.returncode == 0 and "all passed" in run.stdout, run.stdout + run.stderr)
    read = lambda *p: ROOT.joinpath(*p).read_text(encoding="utf-8")
    sdl, hid, dev = read("host", "pad_sdl.c"), read("host", "nn_hid.c"), read("docs", "development.md")
    # the polls note the presses: SDL's under its state lock, in the poll that publishes the buttons
    check('#include "tap_hold.h"' in sdl and "static TapEdges state_taps;" in sdl, "pad_sdl.c has no presses noted")
    ordered(block(sdl, "static void pads_poll(void) {"),
            ["AcquireSRWLockExclusive(&state_lock);", "tap_edges_poll(&state_taps, b, now);", "state_buttons = b;",
             "ReleaseSRWLockExclusive(&state_lock);"], "SDL's poll does not note its presses where it publishes its buttons")
    take = block(sdl, "uint64_t hos_sdl_pads_taps(int64_t now, const int64_t seen_ns[64]) {")
    ordered(take, ["AcquireSRWLockExclusive(&state_lock);", "tap_edges_take(&state_taps, now, seen_ns);",
                   "ReleaseSRWLockExclusive(&state_lock);"], "SDL's presses are not taken under its lock")
    # XInput's thread the same
    check('#include "tap_hold.h"' in hid and "static TapEdges xinput_taps;" in hid, "nn_hid.c has no XInput presses noted")
    ordered(block(hid, "static void xinput_publish(uint64_t raw, const int32_t s[4], int64_t now) {"),
            ["AcquireSRWLockExclusive(&xinput_lock);", "tap_edges_poll(&xinput_taps, raw, now);", "xinput_raw = raw;"],
            "XInput's poll does not note its presses")
    check("xinput_publish(raw, s, now);" in block(hid, "static DWORD WINAPI xinput_main(void *arg) {"),
          "XInput's thread does not hand its poll's time")
    # the hold: by the game clock; off, or counting only, with HOS_TAP_HOLD
    hold = block(hid, "static uint64_t quick_press_hold(int64_t now, uint64_t down, int xinput) {")
    check("tap_hold_off(e) ? 0 : tap_hold_count_only(e) ? 2 : 1;" in hold and 'getenv("HOS_TAP_HOLD")' in hold,
          "HOS_TAP_HOLD does not turn it off, or to counting only")
    check("memcpy(&clock, GP(step + 0xd58), sizeof clock);" in hold and "hos_step_probe" in hold,
          "the frame is not the game clock's (host/input_movie.c's)")
    ordered(hold, ["AcquireSRWLockExclusive(&quick_lock);", "if (tap_frame_begins(&quick_frame, clock, now)) {",
                   "const int64_t *seen = mode == 2 ? quick_frame.seen_any_ns : tap_frame_seen(&quick_frame, clock);",
                   "hos_sdl_pads_taps(now, seen)", "xinput ? xinput_taps_take(now, seen) : 0",
                   "tap_frame_take(&quick_frame, clock, now, mode == 1 ? taken : 0, down);", "tap_count(&count, taken & ~down, now);",
                   "tap_frame_read(&quick_frame, now, down);", "ReleaseSRWLockExclusive(&quick_lock);"],
            "a frame's presses are not taken at its first read and given to every read")
    # where it applies: once the pads are read, before the menu's bits and the bindings
    ordered(block(hid, "static void pads_read(uint64_t *buttons, int32_t stick[4]) {"),
            ["const int n = hos_sdl_pads(&raw, s);", "xinput_read(now, &raw, s);",
             "raw |= quick_press_hold(now, raw, !sdl_pads || poll_xinput_env);", "InterlockedExchange(&pad_raw_now, (LONG)menu);",
             "const uint64_t b = bound_pad_buttons(raw);"], "the hold is not given between the pads' read and the bindings")
    check("| `HOS_TAP_HOLD=0`, `=count` |" in dev, "docs/development.md does not list HOS_TAP_HOLD")
    print("PASS: tap hold: the rule, the presses noted by SDL's and XInput's polls, and the hold in pads_read by the game clock")


if __name__ == "__main__":
    main()
