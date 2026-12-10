"""Alt+Enter toggles fullscreen and presses no button (Enter is Plus by default, and any button can be bound to it; issue #390).

The bound keys' helper (host/nn_hid.c's kmap_down) is compiled alone against fake key states; the window
procedures (host/display.c, host/posix/display_sdl.c) are checked to toggle on Alt+Enter, once per press, and to
leave other Alt keys (Alt+F4) to Windows.

python -I -B tests/test_alt_enter.py [--cc gcc]
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def block(text, marker):
    start = text.index(marker)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def case(text, label):
    """The body of one `case label:` of a switch, up to the next case"""
    start = text.index("case %s:" % label)
    end = text.index("    case ", start + 1)
    return text[start:end]


def check_windows():
    src = (ROOT / "host" / "display.c").read_text(encoding="utf-8")
    sys_down = case(src, "WM_SYSKEYDOWN")
    for need, why in (("VK_RETURN", "Enter"), ("1 << 29", "the Alt bit"), ("1 << 30", "a held key repeating"),
                      ("set_fullscreen(w, !fullscreen)", "the toggle"), ("break;", "other Alt keys to DefWindowProc")):
        if need not in sys_down:
            raise SystemExit("display.c: WM_SYSKEYDOWN lacks %s (%s)" % (need, why))
    if "keymenu_dropped(wp, lp)" not in case(src, "WM_SYSCOMMAND"):
        raise SystemExit("display.c: a lone Alt's SC_KEYMENU goes on to Windows' menu loop (the next key beeps)")
    return case(src, "WM_SYSCHAR")


# ((Triforce) the window's WM_SYSCHAR, compiled as it is: every Alt character but space is taken (Windows beeps at one with
# no menu: Alt+W, Alt+1, Alt+Enter's); Alt+Space goes on to Windows, its system menu, with its parameters as they were
SYSCHAR = r'''#include <stdio.h>
#include <stdlib.h>
typedef unsigned UINT;
typedef unsigned long long WPARAM;
typedef long long LPARAM, LRESULT;
#define WM_SYSCHAR 0x0106
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
static int forwarded;
static WPARAM forwarded_wp;
static LPARAM forwarded_lp;
static LRESULT DefWindowProcA(void *w, UINT msg, WPARAM wp, LPARAM lp) {
    (void)w, (void)msg;
    forwarded++, forwarded_wp = wp, forwarded_lp = lp;
    return 7;
}
static LRESULT proc(void *w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    @CASE@
    }
    return DefWindowProcA(w, msg, wp, lp);
}
int main(void) {
    const LPARAM alt = 1LL << 29 | 0x11LL << 16 | 1;   /* (the Alt bit, a scan code, a repeat count of 1) */
    const char taken[] = {'w', 'W', 'a', '1', '/', '\r'};
    for (unsigned i = 0; i < sizeof taken; i++) {
        forwarded = 0;
        CHECK(proc(0, WM_SYSCHAR, (WPARAM)taken[i], alt) == 0 && !forwarded);
    }
    forwarded = 0;
    CHECK(proc(0, WM_SYSCHAR, ' ', alt | 0x39LL << 16) == 7 && forwarded == 1 && forwarded_wp == ' ' &&
          forwarded_lp == (alt | 0x39LL << 16));
    printf("PASS: every Alt character but space is the window's (no beep); Alt+Space is Windows' menu\n");
    return 0;
}
'''


def check_linux():
    src = (ROOT / "host" / "posix" / "display_sdl.c").read_text(encoding="utf-8")
    if "scancode == 40 && (mod & 0x300)" not in src:
        raise SystemExit("display_sdl.c: Alt+Enter no longer toggles fullscreen")


FIXTURE = r'''#include <stdio.h>
#include <stdlib.h>
#define VK_RETURN 0x0D
#define VK_MENU 0x12
#define VK_TAB 0x09
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
static int held[256];
static int down(int vk) { return held[vk & 255]; }
@KMAP_DOWN@
int main(void) {
    held[VK_RETURN] = 1;
    CHECK(kmap_down(VK_RETURN, down));            /* Enter alone is Plus */
    held[VK_MENU] = 1;
    CHECK(!kmap_down(VK_RETURN, down));           /* Alt+Enter is not */
    held[VK_TAB] = 1;
    CHECK(kmap_down(VK_TAB, down));               /* Alt does not hide the other keys */
    held[VK_RETURN] = 0;
    CHECK(!kmap_down(VK_RETURN, down));
    held[VK_MENU] = 0;
    CHECK(!kmap_down(VK_MENU, down) && kmap_down(VK_TAB, down));
    printf("PASS: Alt+Enter is fullscreen, not Plus\n");
    return 0;
}
'''


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default="gcc")
    a = p.parse_args()
    syschar = check_windows()
    check_linux()
    hid = (ROOT / "host" / "nn_hid.c").read_text(encoding="utf-8")
    fn = block(hid, "static int kmap_down(")
    if "kmap_down(key_bind[i][k], key)" not in hid:
        raise SystemExit("nn_hid.c: the bound keys no longer go through kmap_down")
    with tempfile.TemporaryDirectory(prefix="alt-enter-") as tmp:
        for name, text in (("fixture", FIXTURE.replace("@KMAP_DOWN@", fn)), ("syschar", SYSCHAR.replace("@CASE@", syschar))):
            c = Path(tmp) / (name + ".c")
            exe = Path(tmp) / name
            c.write_text(text, encoding="utf-8")
            subprocess.run([a.cc, "-std=c11", "-Wall", "-Wextra", "-Werror", str(c), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
