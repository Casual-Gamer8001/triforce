"""The item carousel's steps by the mouse and the wheel (host/nn_hid.c item_choice_buttons; host/oot_menu.c; no game).

While L or R shows the row of items in play, the captured mouse's motion is no right stick there (held over, it ran the
choice to the row's end), and for a while it steered nothing at all, the wheel alone turning the row. Now the motion turns
it one item a step (the Controls tab's Mouse turns items, on by default), and the wheel's notches go through the same
scheduler: each ITEM_STEP_COUNTS of motion across at Mouse sensitivity 1 a step, a press of D-pad Left or Right 60 ms long,
the next 120 ms after it began at the earliest, motion during a step dropped (a flick turns one item, nothing comes after
the mouse stops), the wheel's notches first and each in turn.

The scheduler is compiled from nn_hid.c as it is, with stand-ins for the option and the lock, and run. The rest is read in
the source: mouse_stick feeds it and builds no stick over the row (the leak: a push grown under the zeroed output came
through whenever the row's frames paused), read_input and npad_states press the row after the toggles, oot_menu.c tells the
row's frames on every system and hands the wheel's notches over, the row and its option are the menu's and the launcher's.

    python -I -B tests/test_item_choice_steps.py [--cc gcc]
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "gcc"]

ROOT = Path(__file__).resolve().parents[1]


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


FIXTURE = r'''#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
enum { B_A = 0, B_B, B_X, B_Y, B_LS, B_RS, B_L, B_R, B_ZL, B_ZR, B_PLUS, B_MINUS, B_LEFT, B_UP, B_RIGHT, B_DOWN };
enum { HOS_OPT_MOUSE_ITEM_CHOICE = 451 };
typedef int SRWLOCK;
#define SRWLOCK_INIT 0
static void AcquireSRWLockExclusive(SRWLOCK *l) { (void)l; }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { (void)l; }
static int setting = 1;
int rx_option(int id, int otherwise) { return id == HOS_OPT_MOUSE_ITEM_CHOICE ? setting : otherwise; }
@CODE@
#define LEFT (1ULL << B_LEFT)
#define RIGHT (1ULL << B_RIGHT)
static int64_t t = 1000000000LL;
static uint64_t at(int64_t ms, int row, int mouse) { return item_choice_buttons(row, mouse, t + ms * 1000000LL); }
int main(void) {
    (void)item_row_live, (void)item_mouse_live;
    /* (motion under a step: nothing; a step's worth: one press, 60 ms long, none after it) */
    item_choice_motion(100, t);
    CHECK(at(0, 1, 1) == 0);
    item_choice_motion(30, t);
    CHECK(at(1, 1, 1) == RIGHT && at(50, 1, 1) == RIGHT && at(62, 1, 1) == 0 && at(200, 1, 1) == 0);
    /* (a flick: one item, nothing queued; motion during the step is dropped) */
    t += 1000000000LL;
    item_choice_motion(-5000, t);
    CHECK(at(0, 1, 1) == LEFT);
    item_choice_motion(-5000, t + 30000000LL);
    CHECK(at(61, 1, 1) == 0 && at(130, 1, 1) == 0 && at(400, 1, 1) == 0);
    /* (the wheel: each notch a press in turn, 120 ms apart, never netted against one the other way) */
    t += 1000000000LL;
    hos_mouse_item_wheel(-2);
    hos_mouse_item_wheel(1);
    CHECK(at(0, 1, 0) == RIGHT && at(60, 1, 0) == 0);
    CHECK(at(120, 1, 0) == RIGHT && at(240, 1, 0) == LEFT && at(360, 1, 0) == 0);
    /* (the wheel first, then the motion; the motion only with the mouse the game's and the row on) */
    t += 1000000000LL;
    hos_mouse_item_wheel(1);
    item_choice_motion(200, t);
    CHECK(at(0, 1, 1) == LEFT && at(120, 1, 1) == 0);   /* (the motion fell in the wheel's step: dropped) */
    item_choice_motion(200, t + 130000000LL);
    CHECK(at(131, 1, 0) == 0);                           /* (not the player's mouse now: dropped) */
    item_choice_motion(200, t + 300000000LL);
    setting = 0;
    CHECK(at(301, 1, 1) == 0);                           /* (Mouse turns items off) */
    setting = 1;
    /* (the row gone: what waited is dropped) */
    t += 1000000000LL;
    hos_mouse_item_wheel(-3);
    CHECK(at(0, 0, 0) == 0 && at(200, 1, 0) == 0);
    /* (at most 6 notches wait) */
    t += 1000000000LL;
    hos_mouse_item_wheel(-20);
    int n = 0;
    uint64_t was = 0;
    for (int ms = 0; ms < 3000; ms += 20) {
        const uint64_t now = at(ms, 1, 0);
        n += now == RIGHT && was == 0;
        was = now;
    }
    CHECK(n == 6);
    puts("PASS: the item carousel's steps: a step's motion one press, a flick one item, the wheel's notches each in turn, "
         "the row and the setting gate them");
    return 0;
}
'''


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default="gcc")
    a = p.parse_args()
    hid = (ROOT / "host" / "nn_hid.c").read_text(encoding="utf-8")
    menu_c = (ROOT / "host" / "oot_menu.c").read_text(encoding="utf-8")
    start = hid.index("enum { ITEM_STEP_COUNTS")
    code = hid[start:hid.index("/* (end of the item carousel's steps) */")].replace("static __thread", "static")
    with tempfile.TemporaryDirectory(prefix="triforce-item-choice-") as tmp:
        src = Path(tmp) / "t.c"
        src.write_text(FIXTURE.replace("@CODE@", code), encoding="utf-8")
        exe = Path(tmp) / "t.exe"
        subprocess.run([a.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe), "-lm"], check=True)
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        print(r.stdout.strip() or r.stderr.strip())
        check(r.returncode == 0, "the scheduler")
    stick = block(hid, "static int mouse_stick(")
    check("if (captured && mouse_item_choice()) item_choice_motion((invert_x ? -(double)dx : (double)dx) * hos_mouse_sens, now);" in stick,
          "mouse_stick does not step the row by the motion across (Invert mouse horizontal, the sensitivity)")
    check("if (!captured || mouse_item_choice()) look_x = look_y = 0;" in stick, "the pointing stick still builds up over the row")
    read = block(hid, "static void read_input(")
    check("item_row_live = item_mouse_live = 0;" in read and "item_row_live = mouse_item_choice();" in read and
          "item_mouse_live = as_stick && captured && hos_mouse_captured_now() && !deck_builtin_input;" in read,
          "read_input does not say whether the row and the mouse are the player's")
    states = block(hid, "static void npad_states(")
    toggles = states.index("hold_toggle_apply(&toggles")
    steps = states.index("buttons |= item_choice_buttons(item_row, item_row && item_mouse_live, hos_now_ns());")
    check(toggles < steps, "npad_states does not press the row after the toggles")
    check("#ifdef _WIN32" not in block(menu_c, "static void item_choice_seen(") and
          "hos_mouse_item_wheel(wheel);" in block(menu_c, "static void item_choice_tick("),
          "oot_menu.c: the row's frames are told on Windows alone, or the wheel does not go through the steps")
    for f in ("host/display.c", "host/posix/display_sdl.c"):
        check("int hos_mouse_captured_now(void)" in (ROOT / f).read_text(encoding="utf-8"), f + ": no hos_mouse_captured_now")
    menu = (ROOT / "gpu" / "vk" / "vk_menu.cpp").read_text(encoding="utf-8")
    check('{TAB_CONTROLS, "Mouse turns items", &opts.mouse_item_choice, 0, 1, 1, tx_onoff,' in menu, "no Mouse turns items row")
    check("int mouse_item_choice = 1;" in (ROOT / "gpu" / "vk" / "vk_menu.h").read_text(encoding="utf-8"), "Mouse turns items is not on by default")
    check("if (id == HOS_OPT_MOUSE_ITEM_CHOICE) return opts.mouse_item_choice != 0;" in
          (ROOT / "gpu" / "vk" / "vk_replay.cpp").read_text(encoding="utf-8"), "the renderer does not answer HOS_OPT_MOUSE_ITEM_CHOICE")
    check('"Mouse turns items", 0, 1, 1, 1, Choice, tx_onoff' in
          (ROOT / "launcher-rs/crates/tf-features/src/game_options/game_options_schema.rs").read_text(encoding="utf-8"),
          "the launcher has no Mouse turns items row")
    print("PASS: mouse_stick feeds the steps and builds no stick over the row; read_input, npad_states, oot_menu.c, the row")


if __name__ == "__main__":
    main()
