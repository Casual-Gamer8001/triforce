"""The left stick in the menus' pad bits (host/nn_hid.c pad_left_stick_way, pads_read; gpu/vk/vk_menu.cpp; no game).

The Insert menu (and the Mods screen) move by the left stick as by the D-pad (11-17): host/nn_hid.c sets a bit of its own
past HOS_PAD_N for the way it is pushed (HOS_PAD_LS_*), which no binding takes and the game never sees. Each axis past half
its travel was a way of its own, so a push up a little to the side set Up and Right together (the menu moved a row and
changed that row's value), and a stick resting near half pressed again at each wobble. Now one way at a time: the way it
leans most, once past half its travel, held until that axis is back under 30 percent.

pad_left_stick_way is compiled as it is and run; the rest is read in the source: pads_read sets the bits from it with the
last read's as held, and the menu takes them as the D-pad's (held: repeated), not while a binding waits for a button.

    python -I -B tests/test_menu_left_stick.py [--cc gcc]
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


FIXTURE = r'''#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
@ENUM@;
@CODE@
#define BIT(w) (1ULL << HOS_PAD_LS_##w)
int main(void) {
    CHECK(pad_left_stick_way(0, 0, 0) == 0);
    CHECK(pad_left_stick_way(16000, -16000, 0) == 0);              /* (under half: none) */
    CHECK(pad_left_stick_way(0, 20000, 0) == BIT(UP) && pad_left_stick_way(0, -20000, 0) == BIT(DOWN));
    CHECK(pad_left_stick_way(-20000, 0, 0) == BIT(LEFT) && pad_left_stick_way(20000, 0, 0) == BIT(RIGHT));
    CHECK(pad_left_stick_way(18000, 22000, 0) == BIT(UP));         /* (up a little to the side: Up alone) */
    CHECK(pad_left_stick_way(-25000, 20000, 0) == BIT(LEFT));      /* (the way it leans most) */
    CHECK(pad_left_stick_way(0, 12000, BIT(UP)) == BIT(UP));       /* (held past 30 percent) */
    CHECK(pad_left_stick_way(0, 9000, BIT(UP)) == 0);              /* (let go under it) */
    CHECK(pad_left_stick_way(25000, 12000, BIT(UP)) == BIT(UP));   /* (turning toward a side: no new way while held) */
    CHECK(pad_left_stick_way(25000, 5000, BIT(UP)) == BIT(RIGHT)); /* (Up let go: the side now) */
    CHECK(pad_left_stick_way(-32768, 0, BIT(LEFT)) == BIT(LEFT));
    puts("PASS: the left stick in the menus: one way at a time, past half its travel, held until back under 30 percent");
    return 0;
}
'''


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default="gcc")
    a = p.parse_args()
    hid = (ROOT / "host" / "nn_hid.c").read_text(encoding="utf-8")
    api = (ROOT / "gpu" / "vk" / "vk_api.h").read_text(encoding="utf-8")
    menu = (ROOT / "gpu" / "vk" / "vk_menu.cpp").read_text(encoding="utf-8")
    enum = api[api.index("enum { HOS_PAD_LS_UP"):api.index("};", api.index("enum { HOS_PAD_LS_UP")) + 1]
    code = hid[hid.index("#define PAD_LS_ALL"):hid.index("static void pads_read(")]
    with tempfile.TemporaryDirectory(prefix="triforce-menu-left-stick-") as tmp:
        src = Path(tmp) / "t.c"
        src.write_text(FIXTURE.replace("@ENUM@", enum).replace("@CODE@", code), encoding="utf-8")
        exe = Path(tmp) / "t.exe"
        subprocess.run([a.cc, "-std=c11", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)], check=True)
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        print(r.stdout.strip() or r.stderr.strip())
        check(r.returncode == 0, "pad_left_stick_way")
    reads = block(hid, "static void pads_read(")
    check("menu |= pad_left_stick_way(s[0], s[1], (uint64_t)(uint32_t)pad_raw_now & PAD_LS_ALL);" in reads,
          "pads_read does not set the menus' left stick bits by pad_left_stick_way, with the last read's held")
    check("s[1] > 16384) menu |= 1ULL << HOS_PAD_LS_UP" not in reads, "pads_read still sets a way for each axis past half")
    check("press[1] |= pad(HOS_PAD_UP) || pad(HOS_PAD_LS_UP)" in menu and "(raw >> sticks[i] & 1)" in menu,
          "the Insert menu does not take the left stick's bits as the D-pad's, held and pressed")
    print("PASS: pads_read sets them, the Insert menu moves and repeats on them")


if __name__ == "__main__":
    main()
