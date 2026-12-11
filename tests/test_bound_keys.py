"""The keys-only controls (the left stick's and the camera's directions) and the mouse's buttons are bindings like
the Switch's buttons (host/nn_hid.c).

host/nn_hid.c's binding table and its bound_down are compiled alone, against fake key states and a fake
triforce_options.ini: the defaults (WASD, the arrows, the mouse's left button Y and right button ZL), a mouse button
only while the mouse is captured and only once the click that captured it was let go, key_move_up from the file, a
pad_ line for a keys-only control ignored, a key taken from the control that had it, and Enter with Alt still no key.
The walk key (the Insert menu's Walk key row, tests/test_walk_key.py) is no control's key while it is the walk key.
((Triforce, 11-30) A key some control has, or the walk key, is no sensitivity key (key_is_a_control, sens_key): - bound to A
took a fifth off the mouse's sensitivity at every press.
python -I -B tests/test_bound_keys.py   (needs a C compiler)
"""
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def block(text, marker):
    start = text.index(marker)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    while text[end] in ";\n":
        end += 1
        if text[end - 1] == "\n":
            break
    return text[start:end]


def between(text, first, last):
    """from the line that holds first to the end of the block or statement that starts at last"""
    start = text.rindex("\n", 0, text.index(first)) + 1
    return text[start:text.index(last)] + block(text, last)


PRELUDE = r"""
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "vk_api.h"
#include "../../host/hold_toggle.h"   /* ((Triforce) 11-24: hold-to-toggle's latch, beside the bindings) */
typedef long LONG;
typedef unsigned long DWORD;
#define VK_LBUTTON 0x01
#define VK_RBUTTON 0x02
#define VK_MBUTTON 0x04
#define VK_XBUTTON1 0x05
#define VK_XBUTTON2 0x06
#define VK_TAB 0x09
#define VK_RETURN 0x0D
#define VK_SHIFT 0x10
#define VK_CONTROL 0x11
#define VK_MENU 0x12
#define VK_SPACE 0x20
#define VK_LEFT 0x25
#define VK_UP 0x26
#define VK_RIGHT 0x27
#define VK_DOWN 0x28
#define MAX_PATH 260
#define NULL_MODULE 0
static LONG InterlockedExchange(volatile LONG *p, LONG v) { LONG o = *p; *p = v; return o; }
static LONG InterlockedCompareExchange(volatile LONG *p, LONG v, LONG c) { LONG o = *p; if (o == c) *p = v; return o; }
static void Sleep(int ms) { (void)ms; }
/* ((Triforce) hos_bind's and the Layout preset's Auto's lock: one thread here */
typedef int SRWLOCK;
#define SRWLOCK_INIT 0
static void AcquireSRWLockExclusive(SRWLOCK *l) { (void)l; }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { (void)l; }
static void hos_log(const char *f, ...) { (void)f; }
static const char *ini_dir;
/* (the separator the system's own path has: nn_hid.c looks for a backslash first, so a mixed path finds the wrong folder) */
#ifdef _WIN32
#define EXE_SEP "\\"
#else
#define EXE_SEP "/"
#endif
static DWORD GetModuleFileNameA(void *m, char *b, DWORD n) { (void)m; return (DWORD)snprintf(b, n, "%s" EXE_SEP "hookshot.exe", ini_dir); }
#define hos_game_path_a(b,n) GetModuleFileNameA(0,b,n)
static int held[256];
static int key(int vk) { return held[vk & 255]; }
/* ((Triforce, 12-06) the game's menus in front (host/oot_menu.c hos_oot_menu_front) and the renderer's HOS_OPT_MENU_FACE: the
   Nintendo preset's A on the right, B at the bottom, unless a check sets another */
static int menu_front_now, menu_face_now = HOS_PAD_EAST | HOS_PAD_SOUTH << 4;
int hos_oot_menu_front(void) { return menu_front_now; }
/* ((Triforce) the Layout preset row's value (HOS_OPT_PAD_LAYOUT): -1, the menu has not read its file, unless a check sets it */
static int layout_row_now = -1;
int rx_option(int id, int otherwise) {
    return id == HOS_OPT_MENU_FACE ? menu_face_now : id == HOS_OPT_PAD_LAYOUT ? layout_row_now : otherwise;
}
static int tap_hold_off(const char *v) { return v && (!strcmp(v, "0") || !strcmp(v, "off") || !strcmp(v, "no") || !strcmp(v, "false")); }
"""

MAIN = r"""
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
static void release(void) { memset(held, 0, sizeof held); }
int main(int argc, char **argv) {
    (void)argc;
    ini_dir = argv[1];
    binds_load();
    CHECK(hos_binding(HOS_BIND_KEY, HOS_KEY_MOVE_UP, 0) == 'Z');   /* from the file */
    CHECK(hos_binding(HOS_BIND_KEY, HOS_KEY_MOVE_LEFT, 0) == 'A');   /* the default */
    CHECK(hos_binding(HOS_BIND_PAD, HOS_KEY_MOVE_UP, 0) == -1);   /* no gamepad input for a keys-only control */
    CHECK(hos_binding(HOS_BIND_KEY, HOS_SW_Y, 0) == VK_LBUTTON && hos_binding(HOS_BIND_KEY, HOS_SW_ZL, 1) == VK_RBUTTON);
    release(), held['Z'] = 1;
    CHECK(bound_down(HOS_KEY_MOVE_UP, 0));
    release(), held[VK_LEFT] = 1;
    CHECK(bound_down(HOS_KEY_CAM_LEFT, 0));
    /* the mouse's left button: held when the capture begins, it counts only after it was let go */
    release(), held[VK_LBUTTON] = 1;
    mouse_buttons_arm(1, 0);
    CHECK(!bound_down(HOS_SW_Y, 1));
    release(), mouse_buttons_arm(1, 0), held[VK_LBUTTON] = 1, mouse_buttons_arm(1, 0);
    CHECK(bound_down(HOS_SW_Y, 1));
    CHECK(!bound_down(HOS_SW_Y, 0));   /* not while the mouse is not captured */
    mouse_buttons_arm(0, 0);
    CHECK(!bound_down(HOS_SW_Y, 1));   /* a new capture arms again */
    /* one of the game's menus has the mouse: the side buttons stay their controls', the other three are its clicks */
    hos_bind(HOS_BIND_KEY, HOS_SW_B, 1, VK_XBUTTON1), hos_bind(HOS_BIND_KEY, HOS_SW_X, 1, VK_XBUTTON2);
    hos_bind(HOS_BIND_KEY, HOS_SW_R, 1, VK_MBUTTON);
    release(), mouse_buttons_arm(0, 1);
    held[VK_LBUTTON] = held[VK_RBUTTON] = held[VK_MBUTTON] = held[VK_XBUTTON1] = held[VK_XBUTTON2] = 1;
    mouse_buttons_arm(0, 1);
    CHECK(bound_down(HOS_SW_B, 1) && bound_down(HOS_SW_X, 1));
    CHECK(!bound_down(HOS_SW_Y, 1) && !bound_down(HOS_SW_ZL, 1) && !bound_down(HOS_SW_R, 1));
    mouse_buttons_arm(0, 0);           /* the menu closed and the mouse is free: no longer */
    CHECK(!bound_down(HOS_SW_B, 1));
    mouse_buttons_arm(0, 1);           /* held as the next menu opens: only after it was let go */
    CHECK(!bound_down(HOS_SW_B, 1));
    release(), mouse_buttons_arm(0, 1), held[VK_XBUTTON1] = 1, mouse_buttons_arm(1, 0), mouse_buttons_arm(0, 1);
    CHECK(bound_down(HOS_SW_B, 1));    /* from the menu into play and back, held: one press */
    hos_bind(HOS_BIND_KEY, HOS_SW_B, 1, 0), hos_bind(HOS_BIND_KEY, HOS_SW_X, 1, 0), hos_bind(HOS_BIND_KEY, HOS_SW_R, 1, 0);
    release(), mouse_buttons_arm(0, 0);
    /* a key bound to a keys-only control is taken from the button that had it */
    hos_bind(HOS_BIND_KEY, HOS_KEY_CAM_UP, 0, 'E');
    CHECK(hos_binding(HOS_BIND_KEY, HOS_SW_A, 0) == 0 && hos_binding(HOS_BIND_KEY, HOS_KEY_CAM_UP, 0) == 'E');
    hos_bind(HOS_BIND_PAD, HOS_KEY_CAM_UP, 0, HOS_PAD_SOUTH);   /* no gamepad input for it: ignored */
    CHECK(hos_binding(HOS_BIND_PAD, HOS_SW_B, 0) == HOS_PAD_SOUTH);
    /* Enter with Alt is fullscreen, not Plus */
    release(), held[VK_RETURN] = held[VK_MENU] = 1;
    CHECK(!bound_down(HOS_SW_PLUS, 0));
    /* (Triforce) the walk key presses no button while it is the walk key, the other keys as they were; its binding is
       kept, and counts again once it is the walk key no more */
    release(), held[VK_SHIFT] = held[VK_SPACE] = 1;
    CHECK(bound_down(HOS_SW_B, 0) && bound_down(HOS_SW_X, 0));
    walk_vk = VK_SHIFT;
    CHECK(!bound_down(HOS_SW_B, 0) && bound_down(HOS_SW_X, 0));
    CHECK(hos_binding(HOS_BIND_KEY, HOS_SW_B, 0) == VK_SHIFT);
    walk_vk = 'X';   /* (one of a control's two keys: the other still presses it) */
    release(), held['X'] = 1;
    CHECK(!bound_down(HOS_SW_ZR, 0));
    release(), held['F'] = 1;
    CHECK(bound_down(HOS_SW_ZR, 0));
    walk_vk = 0;
    /* (Plus is Tab alone: Enter, which controller software sends for a pad's A, presses nothing) */
    release(), held[VK_RETURN] = 1;
    for (int i = 0; i < HOS_KEY_N; i++) CHECK(!bound_down(i, 0));
    CHECK(hos_binding(HOS_BIND_KEY, HOS_SW_PLUS, 0) == VK_TAB && hos_binding(HOS_BIND_KEY, HOS_SW_PLUS, 1) == 0);
    release(), held[VK_SHIFT] = held[VK_TAB] = 1;
    CHECK(bound_down(HOS_SW_B, 0) && bound_down(HOS_SW_PLUS, 0));
    /* ((Triforce) 11-24) a Switch button's two gamepad inputs, Input 1 and Input 2: the file's pad_a=1,26 (the east face
       button and a rear paddle), an old single one (pad_b), a second that is no input (pad_x); either presses the button */
    const uint64_t face = 1ULL << HOS_PAD_EAST, paddle = 1ULL << HOS_PAD_RPADDLE1, a = 1ULL << HOS_SW_A;
    CHECK(hos_binding(HOS_BIND_PAD, HOS_SW_A, 0) == HOS_PAD_EAST && hos_binding(HOS_BIND_PAD, HOS_SW_A, 1) == HOS_PAD_RPADDLE1);
    CHECK(hos_binding(HOS_BIND_PAD, HOS_SW_B, 1) == -1 && hos_binding(HOS_BIND_PAD, HOS_SW_X, 1) == -1);
    CHECK(bound_pad_buttons(face) == a && bound_pad_buttons(paddle) == a && bound_pad_buttons(face | paddle) == a);
    CHECK(bound_pad_buttons(1ULL << HOS_PAD_TOUCHPAD) == 0 && bound_pad_buttons(1ULL << HOS_PAD_LS_UP) == 0);
    hos_bind(HOS_BIND_PAD, HOS_SW_B, 1, HOS_PAD_RPADDLE1);   /* (taken from A's Input 2: A keeps its Input 1) */
    CHECK(hos_binding(HOS_BIND_PAD, HOS_SW_A, 1) == -1 && bound_pad_buttons(paddle) == 1ULL << HOS_SW_B && bound_pad_buttons(face) == a);
    hos_bind(HOS_BIND_PAD, HOS_SW_B, 1, -1);
    CHECK(bound_pad_buttons(paddle) == 0 && bound_pad_buttons(face) == a);
    {   /* ((Triforce, 12-06) his "if you change the A button to right trigger, you can no longer press A to select things in the
           title menu": A on ZR and X on the right face button. In play the bindings rule; in a game menu the preset's right
           face button is A (not X) and the bottom one B, and A's own trigger still presses A there */
        const int a0 = hos_binding(HOS_BIND_PAD, HOS_SW_A, 0), x0 = hos_binding(HOS_BIND_PAD, HOS_SW_X, 0);
        const uint64_t rt = 1ULL << HOS_PAD_RTRIGGER, east = 1ULL << HOS_PAD_EAST, south = 1ULL << HOS_PAD_SOUTH;
        const uint64_t b_ = 1ULL << HOS_SW_B, x = 1ULL << HOS_SW_X;
        hos_bind(HOS_BIND_PAD, HOS_SW_A, 0, HOS_PAD_RTRIGGER);
        hos_bind(HOS_BIND_PAD, HOS_SW_X, 0, HOS_PAD_EAST);
        CHECK(bound_pad_buttons(rt) == a && bound_pad_buttons(east) == x && bound_pad_buttons(south) == b_);
        menu_front_now = 1;
        CHECK(bound_pad_buttons(east) == a && bound_pad_buttons(rt) == a && bound_pad_buttons(south) == b_);
        CHECK(bound_pad_buttons(east | south) == (a | b_));
        menu_face_now = HOS_PAD_SOUTH | HOS_PAD_EAST << 4;   /* (the Xbox / PC preset: A at the bottom, B on the right) */
        CHECK(bound_pad_buttons(south) == a && bound_pad_buttons(east) == b_);
        menu_face_now = HOS_PAD_EAST | HOS_PAD_EAST << 4;   /* (no two face buttons: the bindings, as in play) */
        CHECK(bound_pad_buttons(east) == x && bound_pad_buttons(rt) == a);
        menu_front_now = 0, menu_face_now = HOS_PAD_EAST | HOS_PAD_SOUTH << 4;
        CHECK(bound_pad_buttons(east) == x);
        hos_bind(HOS_BIND_PAD, HOS_SW_X, 0, x0);
        hos_bind(HOS_BIND_PAD, HOS_SW_A, 0, a0);
        CHECK(bound_pad_buttons(face) == a);
    }
    hos_bind(HOS_BIND_PAD, HOS_SW_A, 1, HOS_PAD_RPADDLE1);
    const int y0 = hos_binding(HOS_BIND_PAD, HOS_SW_Y, 0);   /* (another button's only input into an empty Input 2: refused) */
    hos_bind(HOS_BIND_PAD, HOS_SW_B, 1, y0);
    CHECK(hos_binding(HOS_BIND_PAD, HOS_SW_B, 1) == -1 && hos_binding(HOS_BIND_PAD, HOS_SW_Y, 0) == y0);
    hos_bind(HOS_BIND_PAD, HOS_SW_B, 1, HOS_PAD_EAST);   /* (from a button with an Input 2: taken, its Input 2 moves up) */
    CHECK(hos_binding(HOS_BIND_PAD, HOS_SW_B, 1) == HOS_PAD_EAST);
    CHECK(hos_binding(HOS_BIND_PAD, HOS_SW_A, 0) == HOS_PAD_RPADDLE1 && hos_binding(HOS_BIND_PAD, HOS_SW_A, 1) == -1);
    hos_bind(HOS_BIND_KEY, -1, 0, 0);
    CHECK(hos_binding(HOS_BIND_KEY, HOS_KEY_MOVE_UP, 0) == 'W' && hos_binding(HOS_BIND_KEY, HOS_SW_A, 0) == 'E');
    CHECK(hos_binding(HOS_BIND_PAD, HOS_SW_A, 1) == -1 && hos_binding(HOS_BIND_PAD, HOS_SW_B, 1) == -1);
    /* ((Triforce) the Controls page's per-control reset and confirmed rebinds: a key another control has, asked about (nothing
       changed), then taken; a reset refused while another control has a default, made once it does not; a gamepad input
       another button has, asked about, then traded as hos_bind trades it */
    uint64_t conflicts = 0;
    CHECK(hos_binding_is_default(HOS_SW_A) && hos_binding_is_default(HOS_KEY_MOVE_UP));
    CHECK(!hos_rebind_control(HOS_BIND_KEY, HOS_SW_A, 0, 'W', 0, &conflicts) && conflicts == 1ULL << HOS_KEY_MOVE_UP);
    CHECK(hos_binding(HOS_BIND_KEY, HOS_SW_A, 0) == 'E' && hos_binding(HOS_BIND_KEY, HOS_KEY_MOVE_UP, 0) == 'W');
    CHECK(hos_rebind_control(HOS_BIND_KEY, HOS_SW_A, 0, 'W', conflicts, &conflicts));
    CHECK(hos_binding(HOS_BIND_KEY, HOS_SW_A, 0) == 'W' && hos_binding(HOS_BIND_KEY, HOS_KEY_MOVE_UP, 0) == 0);
    CHECK(!hos_binding_is_default(HOS_SW_A) && !hos_binding_is_default(HOS_KEY_MOVE_UP));
    CHECK(!hos_reset_binding(HOS_KEY_MOVE_UP) && hos_binding(HOS_BIND_KEY, HOS_KEY_MOVE_UP, 0) == 0);
    CHECK(hos_reset_binding(HOS_SW_A) && hos_binding(HOS_BIND_KEY, HOS_SW_A, 0) == 'E' && hos_binding_is_default(HOS_SW_A));
    CHECK(hos_reset_binding(HOS_KEY_MOVE_UP) && hos_binding_is_default(HOS_KEY_MOVE_UP));
    CHECK(!hos_rebind_control(HOS_BIND_PAD, HOS_SW_A, 0, HOS_PAD_SOUTH, 0, &conflicts) && conflicts == 1ULL << HOS_SW_B);
    CHECK(hos_binding(HOS_BIND_PAD, HOS_SW_A, 0) == HOS_PAD_EAST);
    CHECK(hos_rebind_control(HOS_BIND_PAD, HOS_SW_A, 0, HOS_PAD_SOUTH, conflicts, &conflicts));
    CHECK(hos_binding(HOS_BIND_PAD, HOS_SW_A, 0) == HOS_PAD_SOUTH && hos_binding(HOS_BIND_PAD, HOS_SW_B, 0) == HOS_PAD_EAST);
    CHECK(!hos_binding_is_default(HOS_SW_B) && !hos_reset_binding(HOS_SW_B) && !hos_reset_binding(HOS_SW_A));   /* (each has the other's) */
    hos_bind(HOS_BIND_PAD, HOS_SW_A, 0, -1);   /* (cleared: B's default is free) */
    CHECK(hos_reset_binding(HOS_SW_B) && hos_reset_binding(HOS_SW_A) && hos_binding_is_default(HOS_SW_A) && hos_binding_is_default(HOS_SW_B));
    /* ((Triforce, 11-30) the sensitivity keys (- and =, Num - and Num +) are no shortcut while a control has them, nor while
       one is the walk key: bound to A, - took a fifth off the sensitivity at every press (mouse_sens_keys) */
    release();
    CHECK(key_is_a_control('E') && key_is_a_control(VK_TAB) && key_is_a_control(VK_LBUTTON));   /* (A's, Plus's, Y's) */
    CHECK(!key_is_a_control(0xBD) && !key_is_a_control(0x6D) && !key_is_a_control(0xBB) && !key_is_a_control(0x6B));
    CHECK(!key_is_a_control(0));
    held[0xBD] = 1;
    CHECK(sens_key(0xBD));   /* (no control's: the shortcut) */
    hos_bind(HOS_BIND_KEY, HOS_SW_A, 1, 0xBD);
    CHECK(key_is_a_control(0xBD) && !sens_key(0xBD) && bound_down(HOS_SW_A, 0));   /* (A's alone) */
    hos_bind(HOS_BIND_KEY, HOS_SW_A, 1, 0);
    CHECK(!key_is_a_control(0xBD) && sens_key(0xBD));
    hos_bind(HOS_BIND_KEY, HOS_KEY_OC_NOTE_A, 0, 0x6D);   /* (a note row's key, Num -) */
    CHECK(key_is_a_control(0x6D));
    hos_bind(HOS_BIND_KEY, HOS_KEY_OC_NOTE_A, 0, 0);
    walk_vk = 0x6D;
    CHECK(key_is_a_control(0x6D));
    walk_vk = 0;
    CHECK(!key_is_a_control(0x6D));
    release();
    if (!fails) printf("PASS\n");
    return fails != 0;
}
"""


class BoundKeysTests(unittest.TestCase):
    def test_bindings(self):
        compiler = shutil.which("gcc") or shutil.which("clang")
        if not compiler:
            self.skipTest("no C compiler")
        hid = (ROOT / "host" / "nn_hid.c").read_text(encoding="utf-8")
        code = [block(hid, "static int kmap_down("),
                between(hid, "static const char *const bind_names[HOS_KEY_N]", "\nvoid hos_bind("),   # (its definition: the live input declares it)
                block(hid, "static void menu_face("),   # ((Triforce, 12-06) A and B in the game's menus
                block(hid, "static uint64_t bound_pad_buttons("),
                between(hid, "static int mouse_vk_slot(", "static int bound_down("),
                block(hid, "static int key_is_a_control(int vk) {"),   # ((Triforce, 11-30) the sensitivity keys' rule
                block(hid, "static int sens_key("),
                between(hid, "int hos_binding_is_default(", "int hos_rebind_control(")]   # ((Triforce) the per-control reset)
        code = "\n".join(code).replace("GetModuleFileNameA(NULL,", "GetModuleFileNameA(0,")
        read = block(hid, "static void read_input(")
        for needle in ("bound_down(HOS_KEY_MOVE_UP,", "bound_down(HOS_KEY_CAM_RIGHT,", "mouse_buttons_arm(", "bound_down(i, 1)"):
            self.assertIn(needle, read, "read_input does not read the bound keys: " + needle)
        self.assertNotIn("key('W')", read, "read_input still reads WASD itself")
        with tempfile.TemporaryDirectory(prefix="hookshot-bound-keys-") as tmp:
            tmp = Path(tmp)
            # (the options file by its name now: as hookshot_options.ini, the name before, nothing read it)
            (tmp / "triforce_options.ini").write_text("key_move_up=90,0\npad_move_up=0\npad_a=1,26\npad_b=0\npad_x=2,99\n",
                                                      encoding="utf-8")
            (tmp / "t.c").write_text(PRELUDE + code + MAIN, encoding="utf-8")
            binary = tmp / ("t.exe" if sys.platform == "win32" else "t")
            build = subprocess.run([compiler, "-std=gnu11", "-Wall", "-Wno-unused-function", "-I", str(ROOT / "gpu" / "vk"),
                                    "-I", str(ROOT / "gpu"), str(tmp / "t.c"), "-o", str(binary)], text=True, capture_output=True)
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([str(binary), str(tmp)], text=True, capture_output=True, timeout=30)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)

    def test_layout_auto(self):
        """((Triforce) The Layout preset's Auto (host/nn_hid.c layout_auto_tick): a new profile's face buttons follow the first
        controller, a Switch pad's on the right, any other's at the bottom; a file with a layout or a face button bound keeps
        them; the row's choice wins once the menu has read the file; a binding made since is never put back; with no controller
        the faces stay; the face buttons' defaults are Auto's while it has put a PC pad's on"""
        compiler = shutil.which("gcc") or shutil.which("clang")
        if not compiler:
            self.skipTest("no C compiler")
        hid = (ROOT / "host" / "nn_hid.c").read_text(encoding="utf-8")
        code = "\n".join([between(hid, "static const char *const bind_names[HOS_KEY_N]", "\nvoid hos_bind("),
                          between(hid, "int hos_binding_is_default(", "int hos_rebind_control("),
                          block(hid, "static void layout_auto_tick(")])
        code = code.replace("GetModuleFileNameA(NULL,", "GetModuleFileNameA(0,")
        stand_ins = r"""
static int pad_face = -1, xinput_now;   /* (the first SDL controller's face, HOS_PROMPT_*, -1 none; XInput has one) */
int hos_prompts_first_pad_face(void) { return pad_face; }
int hos_xinput_pads(void) { return xinput_now; }
static int64_t clock_ns = 1000000000LL;
static int64_t hos_now_ns(void) { return clock_ns += 300000000LL; }   /* (past the tick's quarter second each time) */
"""
        main = r"""
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
static int faces(int a, int b, int x, int y) {
    return hos_binding(HOS_BIND_PAD, HOS_SW_A, 0) == a && hos_binding(HOS_BIND_PAD, HOS_SW_B, 0) == b &&
           hos_binding(HOS_BIND_PAD, HOS_SW_X, 0) == x && hos_binding(HOS_BIND_PAD, HOS_SW_Y, 0) == y;
}
#define NINTENDO HOS_PAD_EAST, HOS_PAD_SOUTH, HOS_PAD_NORTH, HOS_PAD_WEST
#define PC HOS_PAD_SOUTH, HOS_PAD_EAST, HOS_PAD_WEST, HOS_PAD_NORTH
static void tick(void) { layout_auto_tick(hos_now_ns(), 0); }
int main(int argc, char **argv) {
    ini_dir = argv[1];
    const int auto_file = argv[2][0] == 'a';
    binds_load();
    const int was[4] = {hos_binding(HOS_BIND_PAD, HOS_SW_A, 0), hos_binding(HOS_BIND_PAD, HOS_SW_B, 0),
                        hos_binding(HOS_BIND_PAD, HOS_SW_X, 0), hos_binding(HOS_BIND_PAD, HOS_SW_Y, 0)};
    pad_face = HOS_PROMPT_XBOX, tick();
    if (!auto_file) {   /* (a file with a layout, or a face button bound: nothing moves by itself) */
        CHECK(faces(was[0], was[1], was[2], was[3]));
        return fails != 0;
    }
    CHECK(faces(PC));
    CHECK(hos_binding_is_default(HOS_SW_A) && hos_binding_is_default(HOS_SW_Y));   /* (Auto's are the defaults now) */
    pad_face = -1, tick();
    CHECK(faces(PC));   /* (the pad unplugged: the faces stay) */
    pad_face = HOS_PROMPT_SWITCH, tick();
    CHECK(faces(NINTENDO));   /* (a Pro Controller: A on the right) */
    pad_face = -1, xinput_now = 1, tick();
    CHECK(faces(PC));   /* (XInput alone: an Xbox layout) */
    xinput_now = 0, pad_face = HOS_PROMPT_PS5;
    hos_bind(HOS_BIND_PAD, HOS_SW_ZL, 0, HOS_PAD_SOUTH);   /* (a binding of the player's since: ZL on the bottom, A takes ZL's) */
    tick();
    CHECK(hos_binding(HOS_BIND_PAD, HOS_SW_ZL, 0) == HOS_PAD_SOUTH);   /* (the same kind of pad: nothing put back) */
    CHECK(hos_binding(HOS_BIND_PAD, HOS_SW_A, 0) == HOS_PAD_LTRIGGER);
    CHECK(hos_reset_binding(HOS_SW_ZL) == 0);   /* (A has ZL's default: a reset takes nothing) */
    hos_bind(HOS_BIND_PAD, -1, 0, 0);   /* (Reset to defaults on Auto with a PC pad: its faces) */
    CHECK(faces(PC) && hos_binding(HOS_BIND_PAD, HOS_SW_ZL, 0) == HOS_PAD_LTRIGGER);
    layout_row_now = 0, tick();   /* (the menu read the file, the row is Nintendo now: Auto off, the defaults the Switch's) */
    CHECK(faces(PC) && !hos_binding_is_default(HOS_SW_A));
    pad_face = HOS_PROMPT_SWITCH, tick();
    CHECK(faces(PC));
    layout_row_now = 4, tick();   /* (Auto chosen on the row: at once) */
    CHECK(faces(NINTENDO) && hos_binding_is_default(HOS_SW_A));
    return fails != 0;
}
"""
        with tempfile.TemporaryDirectory(prefix="triforce-layout-auto-") as tmp:
            tmp = Path(tmp)
            (tmp / "t.c").write_text(PRELUDE + stand_ins + code + main, encoding="utf-8")
            binary = tmp / ("t.exe" if sys.platform == "win32" else "t")
            build = subprocess.run([compiler, "-std=gnu11", "-Wall", "-Wno-unused-function", "-I", str(ROOT / "gpu" / "vk"),
                                    "-I", str(ROOT / "gpu"), str(tmp / "t.c"), "-o", str(binary)], text=True, capture_output=True)
            self.assertEqual(build.returncode, 0, build.stderr)
            files = {"new profile": ("key_move_up=90,0\n", "auto"), "no file": (None, "auto"),
                     "Auto saved": ("layout_preset=4\npad_a=1\npad_b=0\n", "auto"),
                     "a layout saved": ("layout_preset=0\n", "fixed"), "a face bound": ("pad_a=0\npad_b=1\n", "fixed"),
                     "Custom saved": ("layout_preset=3\npad_a=0\n", "fixed")}
            for name, (text, kind) in files.items():
                with self.subTest(name):
                    ini = tmp / "triforce_options.ini"
                    if ini.exists():
                        ini.unlink()
                    if text is not None:
                        ini.write_text(text, encoding="utf-8")
                    run = subprocess.run([str(binary), str(tmp), kind], text=True, capture_output=True, timeout=30)
                    self.assertEqual(run.returncode, 0, run.stdout + run.stderr)


if __name__ == "__main__":
    raise SystemExit(unittest.main(verbosity=1))
