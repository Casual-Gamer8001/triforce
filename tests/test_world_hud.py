"""World-space UI in made frames, the first cut: an NPC's speech bubble (BalloonMessage_00, and its nested PaBalloonMessage_00)
moves with the scene in the frames frame generation makes, while the fixed HUD stays as it is.

How (host/hos_ui_tag.c, host/hos_ui_tag.h): the game's picture pack (main+0x15306f4, the wide UI's site) and the text drawer's pack
(f_8155cbe0, main+0x153cd44) say which drawer holds a bubble's picture or text; two wrappers made by nx2/oot_patches.py, around f_81550720 (the picture drawer's draw) and f_8155cd80 (the text
drawer's draw, slot 5 of its class), set a per-thread flag for the draws of such a pane; host/nvn_native.c's draw recorders write a NOP_UI_TAG record when
the flag changes; gpu/vk/vk_replay.cpp keeps it in NvnState and gpu/vk/vk_draw.cpp draws a tagged draw a second time into the
HUD-free picture, so the learned HUD layer reads those pixels as the scene. RX_VK_FG_WORLD_HUD=0, or no frame generation:
the recorders write nothing and the replay draws nothing a second time, as without this change.

- The patches: made once, left alone when made before, left out when the function is not in the code, only in the supported
  build's lift (protect_hearts).
- The wide UI's sites: eleven (the text drawer's own pack, main+0x153cd44, added, calling only the tag hook); the picture pack site's text calls
  the tag hook first, and a site whose word differs is left out.
- The marker's parsing and the second draw's gate, as logic (compiled with a C compiler): on, off, wrong code.
- The wiring: the recorders, the replay's neutral-op lists, the WebGPU replay's explicit no-op, the API version.

python -I -B tests/test_world_hud.py [--cc gcc]
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "gcc"]

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "nx2"))
import oot_patches  # noqa: E402
import oot_wide  # noqa: E402


def check(cond, what):
    if not cond:
        raise SystemExit("FAIL: " + what)


PICTURE_HEAD = "void f_81550720(Ctx *__restrict A64_NOESC c) {\n"
TEXT_HEAD = oot_patches.TEXT_DRAW_HEAD       # (f_8152b670: the prompts' hook, NOT the world wrapper)
EFFECTS_HEAD = "void f_81559230(Ctx *__restrict A64_NOESC c) {\n"   # (the text's effect passes: outline, shadow)
WORLD_TEXT_HEAD = "void f_8155cd80(Ctx *__restrict A64_NOESC c) {\n"   # (the head nx2's emit writes for it: seen by running the lifter on the function)
BODY = "    c->x[19]=c->x[0];\n    c->x[8]=recomp_load64(c,c->x[19] + 56);\nreturn;\n}\n"


def lifted(*heads):
    return '#include "a64.h"\n' + "".join(head + BODY for head in heads)


def run_apply(text, protect_hearts):
    with tempfile.TemporaryDirectory() as gen:
        path = os.path.join(gen, "code_000.c")
        with open(path, "w", encoding="utf-8", newline="") as f:
            f.write(text)
        stdout = sys.stdout
        sys.stdout = open(os.devnull, "w")
        try:
            oot_patches.apply(gen, protect_hearts=protect_hearts)
        finally:
            sys.stdout.close()
            sys.stdout = stdout
        with open(path, encoding="utf-8", newline="") as f:
            return f.read()


def test_patches():
    decl_line = "extern void hos_ui_world_draw(Ctx *c, A64Fn body, int kind);"
    for patch, head, call, decl in (
            (oot_patches.patch_world_picture, oot_patches.PICTURE_DRAW_HEAD,
             "hos_ui_world_draw(c, ui_world_picture_body, 0);", decl_line),
            (oot_patches.patch_world_text, oot_patches.WORLD_TEXT_HEAD,
             "hos_ui_world_draw(c, ui_world_text_body, 1);", decl_line),
            (oot_patches.patch_world_text_effects, oot_patches.EFFECTS_HEAD,
             "hos_ui_world_draw(c, ui_world_effects_body, 2);", decl_line)):
        check(head == {"patch_world_picture": PICTURE_HEAD, "patch_world_text": WORLD_TEXT_HEAD,
                       "patch_world_text_effects": EFFECTS_HEAD}[patch.__name__], "the head the patch wraps: " + patch.__name__)
        once = patch(lifted(head))
        check(once is not None and once.count(call) == 1, "the wrapper is not in the file once: " + call)
        check(once.startswith('#include "a64.h"\n' + decl) or decl in once, "the file does not declare the hook: " + decl)
        check(once.count(head) == 1 and once.count(BODY) == 1, "the entry and the body are not both kept once: " + call)
        check(patch(once) == once, "a file patched before was patched again: " + call)
        check(patch(lifted(head.replace("void f_", "void g_"))) is None, "a file without the function was patched: " + call)
        # (different code: the function's end is not found)
        check(patch(head + "    c->x[0]=1;\n") is None, "a function without an end was patched: " + call)
    # (the text patch comes after the prompts' hook, which stays at f_8152b670: both in one lift, each at its own function)
    both_lift = lifted(WORLD_TEXT_HEAD, TEXT_HEAD)
    both = oot_patches.patch_world_text(oot_patches.patch_text_draw(both_lift))
    check(both.count("hos_prompts_text_draw(c->x[0]);") == 1, "the prompts' hook was lost beside the wrapper")
    check(oot_patches.patch_text_draw(both) == both, "the prompts' hook was added twice beside the wrapper")
    check(oot_patches.patch_world_text(both) == both, "the text wrapper was made twice beside the prompts' hook")
    rev = oot_patches.patch_text_draw(oot_patches.patch_world_text(both_lift))
    check(rev.count("hos_prompts_text_draw(c->x[0]);") == 1 and rev.count("hos_ui_world_draw(c, ui_world_text_body, 1);") == 1,
          "the two text patches collide in the other order")
    # the wrapper is at f_8155cd80 (the text drawer's draw, slot 5) and not at f_8155cbd0 (slot 3, a tail call) or f_8152b670
    entry = both[both.index(WORLD_TEXT_HEAD):]
    check(entry.startswith(WORLD_TEXT_HEAD + "    void ui_world_text_body(Ctx *__restrict A64_NOESC c);\n    hos_ui_world_draw(c, ui_world_text_body, 1);"),
          "f_8155cd80 is not the wrapper's entry")
    at_prompts = both[both.index(TEXT_HEAD):]
    check(at_prompts.startswith(TEXT_HEAD + "    hos_prompts_text_draw(c->x[0]);") and "hos_ui_world_draw" not in at_prompts.split("\n}\n")[0],
          "f_8152b670 still has the world wrapper (its x0 is not a pane)")
    check(oot_patches.patch_world_text(lifted(TEXT_HEAD)) is None, "a lift with f_8152b670 only was given the world text wrapper")
    old_slot3 = "void f_8155cbd0(Ctx *__restrict A64_NOESC c) {\n"
    check(oot_patches.patch_world_text(lifted(old_slot3)) is None, "a lift with f_8155cbd0 only was given the world text wrapper")
    mixed = oot_patches.patch_world_text(lifted(old_slot3, WORLD_TEXT_HEAD, TEXT_HEAD))
    check(mixed.count("hos_ui_world_draw(c, ui_world_text_body, 1);") == 1 and
          mixed[mixed.index(old_slot3):].startswith(old_slot3 + BODY) and
          mixed.index(old_slot3) < mixed.index(WORLD_TEXT_HEAD) and mixed[mixed.index(WORLD_TEXT_HEAD):].startswith(WORLD_TEXT_HEAD + "    void ui_world_text_body"),
          "the wrapper is not at f_8155cd80 alone (f_8155cbd0 and f_8152b670 left as they were)")
    # f_8155cd80 as nx2's emit writes it: many returns and calls, a column-0 brace only at the end; the wrapper encloses it all
    many = ('#include "a64.h"\n' + WORLD_TEXT_HEAD + "    c->x[19]=c->x[0];\n    if (c->x[0]==0) { return; }\nL_a:;\n    f_8152b670(c);\n"
            "    if (c->x[1]) { goto L_b; }\n    c->x[0]=recomp_load64(c,c->x[19] + 8);\nL_b:;\nreturn;\n    c->x[3]=1;\nreturn;\n}\n"
            "void f_next(Ctx *__restrict A64_NOESC c) {\nreturn;\n}\n")
    wr = oot_patches.patch_world_text(many)
    body_at = wr.index("void ui_world_text_body(")
    check(wr.count("return;") == many.count("return;") and wr[body_at:wr.index("void f_next(")].count("return;") == 3 and
          wr[body_at:wr.index("void f_next(")].rstrip().endswith("return;\n}") and wr.index("void f_next(") > body_at,
          "the wrapper does not enclose every return of f_8155cd80's body")
    check(wr[wr.index(WORLD_TEXT_HEAD):body_at].count("return;") == 0, "the wrapper's entry has a return of the body in it")
    # a body whose last statement is a call keeps it inside the wrapped body
    tail = '#include "a64.h"\n' + WORLD_TEXT_HEAD + "    c->x[0]=recomp_load64(c,c->x[0] + 8);\nTAILCALL(f_8152b670);\n}\n"
    wrapped = oot_patches.patch_world_text(tail)
    check(wrapped is not None and wrapped.count("TAILCALL(f_8152b670);") == 1 and
          wrapped.index("hos_ui_world_draw(c, ui_world_text_body, 1);") < wrapped.rindex("void ui_world_text_body(") < wrapped.index("TAILCALL(f_8152b670);"),
          "the tail call is not kept inside the wrapped body")
    # the effects wrapper (f_81559230) is made on a lift with it, once, not on one without, and in any order with the other two
    fx = oot_patches.patch_world_text_effects(lifted(EFFECTS_HEAD, WORLD_TEXT_HEAD, PICTURE_HEAD))
    check(fx.count("hos_ui_world_draw(c, ui_world_effects_body, 2);") == 1 and "ui_world_text_body" not in fx.replace("extern", "") and
          fx[fx.index(EFFECTS_HEAD):].startswith(EFFECTS_HEAD + "    void ui_world_effects_body(Ctx *__restrict A64_NOESC c);\n    hos_ui_world_draw(c, ui_world_effects_body, 2);"),
          "the effects wrapper is not at f_81559230 alone")
    check(oot_patches.patch_world_text_effects(fx) == fx, "the effects wrapper was made twice")
    check(oot_patches.patch_world_text_effects(lifted(WORLD_TEXT_HEAD, PICTURE_HEAD)) is None, "a lift without f_81559230 got the effects wrapper")
    steps = (oot_patches.patch_world_picture, oot_patches.patch_world_text, oot_patches.patch_world_text_effects)
    outs = set()
    for order in ((0, 1, 2), (2, 1, 0), (1, 2, 0), (2, 0, 1)):
        t = lifted(PICTURE_HEAD, WORLD_TEXT_HEAD, EFFECTS_HEAD)
        for k in order:
            t = steps[k](t)
        outs.add(t)
        for call in ("ui_world_picture_body, 0", "ui_world_text_body, 1", "ui_world_effects_body, 2"):
            check(t.count("hos_ui_world_draw(c, " + call + ");") == 1, "a wrapper is missing or doubled in order %s: %s" % (order, call))
        check(t.count("extern void hos_ui_world_draw") == 1, "the declaration is not once in order %s" % (order,))
    check(len({o.count("hos_ui_world_draw") for o in outs}) == 1, "the wrappers differ by order")
    # (apply: in the supported build's lift, once; not in another build's)
    got = run_apply(lifted(PICTURE_HEAD, WORLD_TEXT_HEAD, EFFECTS_HEAD, TEXT_HEAD), True)
    check(got.count("hos_ui_world_draw(c, ui_world_effects_body, 2);") == 1, "the supported lift's text effects have no wrapper once")
    check(got.count("hos_ui_world_draw(c, ui_world_picture_body, 0);") == 1, "the supported lift's picture draw has no wrapper once")
    check(got.count("hos_ui_world_draw(c, ui_world_text_body, 1);") == 1, "the supported lift's text draw has no wrapper once")
    check(got.index("hos_ui_world_draw(c, ui_world_text_body, 1);") < got.index(TEXT_HEAD), "apply wrapped f_8152b670, not f_8155cd80")
    check(run_apply(got, True) == got, "apply made the wrappers twice over a lift patched before")
    # (code that differs: f_8155cd80 absent, so nothing is wrapped for the text, the picture's wrapper is still made)
    other = run_apply(lifted(PICTURE_HEAD, TEXT_HEAD), True)
    check(other.count("hos_ui_world_draw") == 1 + 1 and "ui_world_text_body" not in other.replace("extern", ""),
          "a lift without f_8155cd80 got a text wrapper")
    plain = run_apply(lifted(PICTURE_HEAD, WORLD_TEXT_HEAD, EFFECTS_HEAD, TEXT_HEAD), False)
    check("hos_ui_world_draw" not in plain, "another build's lift got the world UI's wrappers")


class Lifter:
    def __init__(self):
        self.after = {}


class Img:
    def __init__(self, words):
        self.words = words

    def word(self, pc):
        return self.words.get(pc)


def test_sites():
    # ((Triforce, 12-05) eleven: Triforce's list engine site (UI_LIST_SETUP) came before the text pack site)
    check(len(oot_wide.UI_SITES) == 11, "the wide UI's sites are not eleven")
    pack = [s for s in oot_wide.UI_SITES if s[0] == 0x15306f4]
    check(len(pack) == 1, "the picture pack site is not once in the wide UI's sites")
    text = pack[0][2]
    check("hos_ui_world_pack(c)" in text and "hos_wide_ui_bg(c)" in text, "the pack site does not call both hooks")
    check(text.index("hos_ui_world_pack(c)") < text.index("hos_wide_ui_bg(c)"),
          "the tag hook does not run before the wide UI's (which returns early while it is off)")
    check(text.count("hos_wide_ui_bg(c)") == 1, "upstream's pack call is not kept once")
    # the text drawer's own pack: the same instruction word as the picture's, only the tag call (the pause background stays pictures only)
    tpack = [s for s in oot_wide.UI_SITES if s[0] == 0x153cd44]
    check(len(tpack) == 1 and tpack[0][1] == 0xa940a7e8 and tpack[0][1] == pack[0][1], "the text pack site is not once, with the picture pack's word")
    check("hos_ui_world_pack_text(c)" in tpack[0][2] and "hos_wide_ui" not in tpack[0][2] and "hos_ui_world_pack(c)" not in tpack[0][2],
          "the text pack site calls more than the tag hook")
    check("hos_ui_world_pack_text" not in text, "the picture pack site calls the text hook")
    lf = Lifter()
    stdout = sys.stdout
    sys.stdout = open(os.devnull, "w")
    try:
        oot_wide.install(lf, Img({oot_wide.MAIN + o: w for o, w, _ in oot_wide.SITES}))
    finally:
        sys.stdout.close()
        sys.stdout = stdout
    check(oot_wide.MAIN + 0x153cd44 in lf.after, "the text pack site was not installed")
    draw = [s for s in oot_wide.UI_SITES if s[0] == 0x1530740]
    check(len(draw) == 1 and "hos_wide_ui_bg_draw(c)" in draw[0][2], "upstream's picture draw call was changed")
    for off, word, _ in oot_wide.UI_SITES:
        words = {oot_wide.MAIN + o: w for o, w, _ in oot_wide.SITES}
        lifter = Lifter()
        words[oot_wide.MAIN + off] ^= 1   # (another build's word)
        stdout = sys.stdout
        sys.stdout = open(os.devnull, "w")
        try:
            n = oot_wide.install(lifter, Img(words))
        finally:
            sys.stdout.close()
            sys.stdout = stdout
        check(oot_wide.MAIN + off not in lifter.after, "a site whose word differs was installed: %#x" % off)
        check(n == len(oot_wide.SITES) - 1, "a site whose word differs was counted: %#x" % off)


C_TEST = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "%(root)s/host/hos_ui_tag.h"
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%%d %%s\n", __LINE__, #x); exit(1); } } while (0)
int main(void) {
    /* the panes that are world-space: a speech bubble and its nested part, by the layout's name only */
    CHECK(hos_ui_world_layout("BalloonMessage_00"));
    CHECK(hos_ui_world_layout("PaBalloonMessage_00"));
    /* every other layout is fixed HUD (no visible jitter in made frames): the 3D status panes, the dive gauge and the pick-up
       window are not world layouts, and neither is Pointer_00 (tagged, the hookshot reticle left afterimages in made frames: in-game A/B
       2026-12-01, clean with RX_VK_FG_WORLD_HUD=0), PaReplaceIcon_00 (also nested in the screen-fixed menus) or DemoNickname_00 */
    CHECK(!hos_ui_world_layout("PlayerStatus3D_00"));
    CHECK(!hos_ui_world_layout("PaDiveGauge_00"));
    CHECK(!hos_ui_world_layout("PickUpWin_00"));
    CHECK(!hos_ui_world_layout("Pointer_00"));
    CHECK(!hos_ui_world_layout("PaReplaceIcon_00"));
    CHECK(!hos_ui_world_layout("DemoNickname_00"));
    CHECK(!hos_ui_world_layout("MapMenu_00"));
    CHECK(!hos_ui_world_layout("pointer_00"));
    CHECK(!hos_ui_world_layout("BalloonMessage_0"));
    CHECK(!hos_ui_world_layout("BalloonMessage_000"));
    CHECK(!hos_ui_world_layout("PlayerStatus_00"));
    CHECK(!hos_ui_world_layout("BalloonMessage_000"));
    CHECK(!hos_ui_world_layout("BalloonMessage_0"));
    CHECK(!hos_ui_world_layout(""));
    CHECK(!hos_ui_world_layout(NULL));
    /* the record the recorders write: only when the flag changed; parsed back as written */
    uint8_t buf[64];
    int last = 0;
    CHECK(hos_ui_tag_emit(buf, &last, 0) == 0 && last == 0);
    CHECK(hos_ui_tag_emit(buf, &last, 1) == sizeof(nvn_op_hdr) + sizeof(nvn_p_ui_tag) && last == 1);
    uint32_t tag = 7;
    CHECK(hos_ui_tag_parse(buf, &tag) && tag == 1);
    nvn_op_hdr hdr;
    memcpy(&hdr, buf, sizeof hdr);
    CHECK(hdr.op == NOP_UI_TAG && hdr.size %% 8 == 0);
    CHECK(hos_ui_tag_emit(buf, &last, 1) == 0 && last == 1);   /* (the same again: nothing) */
    CHECK(hos_ui_tag_emit(buf, &last, 0) != 0 && last == 0);
    CHECK(hos_ui_tag_parse(buf, &tag) && tag == 0);
    memset(buf, 0, sizeof buf);
    hdr.op = NOP_DRAW, hdr.size = 16;
    memcpy(buf, &hdr, sizeof hdr);
    CHECK(!hos_ui_tag_parse(buf, &tag));   /* (another op is not a tag) */
    /* off (the flag never set): a long stream of draws gets no record at all, as without this change */
    last = 0;
    uint32_t bytes = 0;
    for (int i = 0; i < 1000; i++) bytes += hos_ui_tag_emit(buf, &last, 0);
    CHECK(bytes == 0);
    /* one bubble among draws: two records, a change in and a change out */
    static const int flags[] = {0, 0, 1, 1, 1, 0, 0};
    last = 0, bytes = 0;
    for (unsigned i = 0; i < sizeof flags / sizeof *flags; i++) bytes += hos_ui_tag_emit(buf, &last, flags[i]);
    CHECK(bytes == 2 * (sizeof(nvn_op_hdr) + sizeof(nvn_p_ui_tag)));
    /* a tag change anywhere in the HUD's draws (a tagged piece between HUD panes, not only after them): the recorder
       writes a change in before it and a change out after it, the replay's state (NOP_UI_TAG, ui_tag) is the flag at every draw, and
       a stream that goes HUD, piece, HUD, piece, piece, HUD tags exactly the pieces */
    {
        static const int draws[] = {0, 0, 1, 0, 0, 1, 1, 0, 1, 0};   /* the flag when each draw is recorded */
        int rec_last = 0, replay_tag = 0, records = 0, seen = 0;
        uint8_t rec[64];
        for (unsigned i = 0; i < sizeof draws / sizeof *draws; i++) {
            if (hos_ui_tag_emit(rec, &rec_last, draws[i])) {
                uint32_t t = 9;
                CHECK(hos_ui_tag_parse(rec, &t));
                replay_tag = (int)t, records++;
            }
            CHECK(replay_tag == draws[i]);   /* the replay's tag at this draw is the recorded flag */
            seen += replay_tag;
        }
        CHECK(seen == 4 && records == 6);   /* 4 tagged draws, 3 runs in and 3 out of them */
    }
    /* the record compare guard: a drawer rebuilt for another picture is not the pane's */
    const uint64_t packed[3] = {0x1000, 0x2000, 0x3000};
    uint64_t now3[3] = {0x1000, 0x2000, 0x3000};
    CHECK(hos_ui_record_matches(packed, now3));
    now3[2] = 0x3008;
    CHECK(!hos_ui_record_matches(packed, now3));
    puts("PASS");
    return 0;
}
'''


def test_logic(cc):
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "t.c"
        src.write_text(C_TEST % {"root": ROOT.as_posix()}, encoding="utf-8")
        exe = Path(tmp) / "t"
        build = subprocess.run([cc, "-std=gnu11", "-Wall", "-Werror", "-O1", "-I", str(ROOT / "gpu" / "render"), str(src), "-o", str(exe)],
                               text=True, capture_output=True)
        check(build.returncode == 0, "the logic test did not compile:\n" + build.stderr)
        run = subprocess.run([str(exe)], text=True, capture_output=True, timeout=30)
        check(run.returncode == 0 and "PASS" in run.stdout, "the logic test failed:\n" + run.stdout + run.stderr)


DRAWERS_TEST = r"""
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "%(root)s/host/hos_ui_tag.h"
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%%d %%s\n", __LINE__, #x); exit(1); } } while (0)
static HosUiDrawers T;
static const uint64_t W[3] = {0x1000, 0x2000, 0x3000};
static void *pack_thread(void *arg) { (void)arg; hos_ui_drawers_note(&T, 0x7f0010, W); return NULL; }
static void *forget_thread(void *arg) { (void)arg; hos_ui_drawers_forget(&T, 0x7f0010); return NULL; }
static int found_here(uint64_t drawer, const uint64_t now[3]) {
    uint64_t saved[3];
    return hos_ui_drawers_get(&T, drawer, saved) && hos_ui_record_matches(saved, now);
}
/* a writer flips a drawer between two coherent records while readers must never see a mix */
static volatile int stop;
static void *flip_thread(void *arg) {
    (void)arg;
    uint64_t a[3] = {1, 1, 1}, b[3] = {2, 2, 2};
    for (unsigned i = 0; !stop; i++) hos_ui_drawers_note(&T, 0x9990, (i & 1) ? a : b);
    return NULL;
}
static void *read_thread(void *arg) {
    long torn = 0;
    for (int i = 0; i < 2000000; i++) {
        uint64_t w[3];
        if (hos_ui_drawers_get(&T, 0x9990, w) && !(w[0] == w[1] && w[1] == w[2])) torn++;
    }
    *(long *)arg = torn;
    return NULL;
}
int main(void) {
    pthread_t t;
    /* a pack on one thread is found by a draw on another */
    CHECK(!found_here(0x7f0010, W));
    pthread_create(&t, NULL, pack_thread, NULL), pthread_join(t, NULL);
    CHECK(found_here(0x7f0010, W));
    /* a word mismatch still refuses */
    uint64_t other[3] = {0x1000, 0x2000, 0x3008};
    CHECK(!found_here(0x7f0010, other));
    CHECK(!found_here(0x7f0020, W));   /* (another drawer: a miss) */
    /* a drawer re-packed for a non-bubble pane is forgotten for every thread; another drawer's slot is left alone */
    hos_ui_drawers_forget(&T, 0x7f0020);
    CHECK(found_here(0x7f0010, W));
    pthread_create(&t, NULL, forget_thread, NULL), pthread_join(t, NULL);
    CHECK(!found_here(0x7f0010, W));
    /* drawers that collided in the old direct-mapped table ((d >> 4) %% 64) are both kept */
    {
        HosUiDrawers *u = calloc(1, sizeof *u);
        uint64_t x = 0x1000, y = 0x1000 + 0x400, wx[3] = {1, 2, 3}, wy[3] = {4, 5, 6};
        CHECK(((x >> 4) %% 64) == ((y >> 4) %% 64));
        hos_ui_drawers_note(u, x, wx), hos_ui_drawers_note(u, y, wy);
        uint64_t o[3];
        CHECK(hos_ui_drawers_get(u, x, o) && o[0] == 1 && hos_ui_drawers_get(u, y, o) && o[0] == 4);
        /* 8 drawers in one bucket are all kept, a 9th evicts the least recently USED (a get counts as use, not only the note) */
        uint64_t in[10], n = 0;
        for (uint64_t d = 0x10000; n < 10; d += 16) if (hos_ui_bucket_of(d) == 5) in[n++] = d;
        for (int i = 0; i < 8; i++) CHECK(hos_ui_drawers_note(u, in[i], wx) == 0);
        for (int i = 0; i < 8; i++) CHECK(hos_ui_drawers_get(u, in[i], o));
        CHECK(hos_ui_drawers_get(u, in[0], o));       /* (in[0] is the oldest note but now the most recently used) */
        CHECK(hos_ui_drawers_note(u, in[8], wy) == 1);   /* (evicted another live drawer) */
        CHECK(hos_ui_drawers_get(u, in[0], o));        /* (survives) */
        CHECK(!hos_ui_drawers_get(u, in[1], o));       /* (the least recently used went) */
        for (int i = 2; i < 9; i++) CHECK(hos_ui_drawers_get(u, in[i], o));
        /* a drawer noted again takes its own way: no eviction, the words are replaced */
        CHECK(hos_ui_drawers_note(u, in[3], wy) == 0 && hos_ui_drawers_get(u, in[3], o) && o[0] == 4);
        /* a get of an absent drawer in a full bucket is a miss, and forget of one not in the table leaves the others */
        CHECK(!hos_ui_drawers_get(u, in[9], o));
        hos_ui_drawers_forget(u, in[9]);
        for (int i = 2; i < 9; i++) CHECK(hos_ui_drawers_get(u, in[i], o));
        CHECK(hos_ui_drawers_get(u, x, o) && hos_ui_drawers_get(u, y, o));
        /* forget clears only its own way */
        hos_ui_drawers_forget(u, in[4]);
        CHECK(!hos_ui_drawers_get(u, in[4], o) && hos_ui_drawers_get(u, in[5], o) && hos_ui_drawers_get(u, in[0], o));
        /* the freed way is taken before anything is evicted */
        CHECK(hos_ui_drawers_note(u, in[9], wx) == 0 && hos_ui_drawers_get(u, in[9], o) && hos_ui_drawers_get(u, in[0], o));
        free(u);
    }
    /* the slot's words are never torn under a racing re-pack */
    pthread_t w, r[3];
    long torn[3] = {0, 0, 0};
    pthread_create(&w, NULL, flip_thread, NULL);
    for (int i = 0; i < 3; i++) pthread_create(&r[i], NULL, read_thread, &torn[i]);
    for (int i = 0; i < 3; i++) pthread_join(r[i], NULL);
    stop = 1;
    pthread_join(w, NULL);
    CHECK(torn[0] == 0 && torn[1] == 0 && torn[2] == 0);
    /* picture and text tags are counted apart, each logging at its own 1st and every 4096th */
    HosUiCount pic = {0}, txt = {0};
    int lines = 0;
    for (int i = 0; i < 4096; i++) lines += hos_ui_count_hit(&pic);
    CHECK(lines == 2);
    CHECK(hos_ui_count_hit(&txt) == 1);   /* (the text's own first) */
    CHECK(hos_ui_count_hit(&txt) == 0);
    CHECK(pic.n == 4096 && txt.n == 2);
    puts("PASS");
    return 0;
}
"""


def drawer_table_shared(uitag):
    """the host's drawer table is one for every thread (none _Thread_local), and the shared table's calls are used"""
    tls = r"(?:_Thread_local|__thread|thread_local)"   # (the qualifier before or after the type)
    return (not re.search(tls + r"[^;]*\bHosUiDrawers\b|\bHosUiDrawers\b[^;]*\b" + tls, uitag) and "hos_ui_drawers_get(" in uitag and "hos_ui_drawers_note(" in uitag)


def count_note_uses_add(uitag):
    body = uitag[uitag.index("static void count_note("):]
    body = body[:body.index("\n}\n")]
    return "= hos_ui_count_add(c)" in body and "c->n" not in body


def lock_is_ttas(header):
    body = header[header.index("static inline void hos_ui_drawers_lock("):]
    body = body[:body.index("\n}\n")]
    return ("__atomic_exchange_n(&t->lock" in body and "__atomic_load_n(&t->lock, __ATOMIC_RELAXED)" in body and "hos_ui_cpu_relax()" in body
            and "__builtin_ia32_pause()" in header[header.index("hos_ui_cpu_relax(void)"):] and "#if defined(__x86_64__)" in header)


def test_drawers(cc):
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "d.c"
        src.write_text(DRAWERS_TEST % {"root": ROOT.as_posix()}, encoding="utf-8")
        exe = Path(tmp) / "d"
        build = subprocess.run([cc, "-std=gnu11", "-Wall", "-Werror", "-O1", "-I", str(ROOT / "gpu" / "render"), str(src), "-o", str(exe), "-lpthread"],
                               text=True, capture_output=True)
        check(build.returncode == 0, "the drawer table test did not compile:\n" + build.stderr)
        run = subprocess.run([str(exe)], text=True, capture_output=True, timeout=120)
        check(run.returncode == 0 and "PASS" in run.stdout, "the drawer table test failed:\n" + run.stdout + run.stderr)
    # production uses the shared table, not a per-thread one, and counts picture and text apart
    uitag = read("host/hos_ui_tag.c")
    check(drawer_table_shared(uitag), "the host does not use the shared drawer table")
    # (the guard bites: a per-thread drawer table, the way it was once written, and the host with none at all, are refused)
    check(not drawer_table_shared(uitag.replace("static HosUiDrawers drawers;", "static _Thread_local HosUiDrawers drawers;")),
          "the guard lets a _Thread_local drawer table through")
    check(not drawer_table_shared(uitag.replace("static HosUiDrawers drawers;", "static _Thread_local\n    HosUiDrawers drawers;")),
          "the guard lets a split _Thread_local drawer table through")
    check(not drawer_table_shared(uitag.replace("static HosUiDrawers drawers;", "static __thread HosUiDrawers drawers;")),
          "the guard lets a __thread drawer table through")
    check(not drawer_table_shared(uitag.replace("static HosUiDrawers drawers;", "static HosUiDrawers _Thread_local drawers;")),
          "the guard lets a drawer table with the qualifier after the type through")
    check(not drawer_table_shared(uitag.replace("static HosUiDrawers drawers;", "static HosUiDrawers __thread drawers;")),
          "the guard lets a drawer table with __thread after the type through")
    check(not drawer_table_shared(uitag.replace("hos_ui_drawers_get(", "other_get(")), "the guard lets a host without the shared lookup through")
    # (the count is the value the call's own add made: not a plain read of the counter after it)
    check(count_note_uses_add(uitag), "count_note does not log the value its own atomic add returned")
    check(not count_note_uses_add(uitag.replace("hos_ui_count_add(c)", "c->n")), "the guard lets count_note read the counter again")
    # (the pack-side lock spins on a plain load with a pause, the x86 one only where the host is x86)
    header = read("host/hos_ui_tag.h")
    check(lock_is_ttas(header), "the drawer table's lock is not test and test-and-set with a pause")
    check(not lock_is_ttas(header.replace("hos_ui_cpu_relax();", "")), "the guard lets a spin without a pause through")
    check(not lock_is_ttas(header.replace("__atomic_load_n(&t->lock, __ATOMIC_RELAXED)", "1")), "the guard lets a spin without the plain load through")
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "p.c"
        src.write_text('#include "%s/host/hos_ui_tag.h"\nint main(void) { HosUiDrawers t = {0}; uint64_t w[3] = {1, 2, 3}; hos_ui_drawers_note(&t, 16, w); return 0; }\n'
                       % ROOT.as_posix(), encoding="utf-8")
        build = subprocess.run([cc, "-std=gnu11", "-Wall", "-Werror", "-O1", "-I", str(ROOT / "gpu" / "render"), str(src), "-o", str(Path(tmp) / "p")],
                               text=True, capture_output=True)
        check(build.returncode == 0, "the lock does not compile:\n" + build.stderr)
    check("count_note(&pic_draws," in uitag and "count_note(&text_draws," in uitag, "picture and text tags are not counted apart")
    check("&pack_n," in uitag and "&pack_text_n," in uitag, "picture and text packs are not counted apart")
    check("text_pane_of" not in uitag and "TEXT_PANE" not in uitag, "the host still reads [x0+8] for the decision")


# the production decision (host/hos_ui_tag.c compiled as it is, against a stub hos.h that reads real memory): a draw, picture or text,
# is a bubble's when its drawer is in a pack's table with the same words; [x0+8] is not read for it
FAKE_HOS_H = r"""
#pragma once
#include <stdint.h>
#include <stdio.h>
typedef struct { uint64_t x[32]; } Ctx;
typedef void (*A64Fn)(Ctx *);
static inline uint64_t recomp_load64(Ctx *c, uint64_t a) { (void)c; return *(const uint64_t *)(uintptr_t)a; }
static inline uint64_t recomp_load8(Ctx *c, uint64_t a) { (void)c; return *(const uint8_t *)(uintptr_t)a; }
static inline void hos_log(const char *f, ...) { (void)f; }
"""

DECISION_TEST = r"""
#include <stdlib.h>
#include "hos_ui_tag.c"
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%%d %%s\n", __LINE__, #x); exit(1); } } while (0)
typedef struct { char name[72]; } Str;
typedef struct { uint64_t res; } Res;
static uint8_t mem_layout[2][0x100 + 0x20], mem_res[2][0x40], mem_pane[3][0x40];
static Str names[2] = {{"PaBalloonMessage_00"}, {"PlayerStatus_00"}};
static uint8_t drawer_mem[10][0x80];
static uint64_t nested_inner_drawer;
static int seen;
static void body(Ctx *c) { (void)c; seen = hos_ui_tag_now; }
static uint64_t P(void *p) { return (uint64_t)(uintptr_t)p; }
static void put(void *base, unsigned off, uint64_t v) { memcpy((uint8_t *)base + off, &v, 8); }
static uint64_t make_pane(int i, int which) {   /* pane i with the layout of names[which] */
    put(mem_res[which], 0x18, P(names[which].name));
    put(mem_layout[which], 0xf8, P(mem_res[which]));
    put(mem_pane[i], 0x18, P(mem_layout[which]));
    return P(mem_pane[i]);
}
static void words(int d, uint64_t a, uint64_t b, uint64_t c) { put(drawer_mem[d], 0x48, a), put(drawer_mem[d], 0x50, b), put(drawer_mem[d], 0x58, c); }
static void pack_with(int d, uint64_t pane, int text) {   /* the pack site: x19 the drawer, x20 its pane, the words at sp+8 */
    Ctx c = {{0}};
    uint64_t out[4] = {0, 0x11, 0x22, 0x33};
    c.x[19] = P(drawer_mem[d]), c.x[20] = pane, c.x[31] = P(out);
    if (text) hos_ui_world_pack_text(&c); else hos_ui_world_pack(&c);
}
static void pack(int d, uint64_t pane) { pack_with(d, pane, 0); }
static void pack_text(int d, uint64_t pane) { pack_with(d, pane, 1); }
static int tagged_text(uint64_t x0) {
    Ctx c = {{0}};
    c.x[0] = x0;
    seen = -1;
    hos_ui_world_draw(&c, body, 1);
    CHECK(seen == 0 || seen == 1);
    CHECK(hos_ui_tag_now == 0);   /* (put back on the way out) */
    return seen;
}
static int tagged_pic(uint64_t x0) {
    Ctx c = {{0}};
    c.x[0] = x0;
    seen = -1;
    hos_ui_world_draw(&c, body, 0);
    CHECK(seen == 0 || seen == 1);
    CHECK(hos_ui_tag_now == 0);
    return seen;
}
static int seen_in, seen_after_inner;
static void inner_body(Ctx *c) { (void)c; seen_in = hos_ui_tag_now; }
static void nested_body(Ctx *c) {   /* f_81559230's body calling f_8155cd80 (a wrapped text draw) and then drawing the passes itself */
    Ctx t = {{0}};
    t.x[0] = nested_inner_drawer;
    seen = -1;
    hos_ui_world_draw(&t, inner_body, 1);
    seen_after_inner = hos_ui_tag_now;
    seen = hos_ui_tag_now;
}
static int tagged_effects(uint64_t x0, uint64_t pane) {
    Ctx c = {{0}};
    c.x[0] = x0;
    c.x[1] = pane;
    seen = -1;
    hos_ui_world_draw(&c, body, 2);
    CHECK(seen == 0 || seen == 1);
    CHECK(hos_ui_tag_now == 0);   /* (put back on the way out) */
    return seen;
}
int main(void) {
    hos_ui_world_set(1);
    const uint64_t bubble = make_pane(0, 0), plain = make_pane(1, 1);
    for (int d = 0; d < 10; d++) words(d, 0x11, 0x22, 0x33);
    /* a text drawer noted at the text pack with a bubble's pane and matching words: tagged */
    pack_text(0, bubble);
    CHECK(tagged_text(P(drawer_mem[0])) == 1);
    /* ...whatever [x0+8] holds: it is not read (a bubble's pane there does not tag a drawer the pack never noted) */
    put(drawer_mem[1], 8, bubble);
    CHECK(tagged_text(P(drawer_mem[1])) == 0);
    /* ...and a bubble's text drawer with a non-bubble value at +8 is still tagged */
    put(drawer_mem[0], 8, plain);
    CHECK(tagged_text(P(drawer_mem[0])) == 1);
    /* the words changed (the drawer rebuilt for another text): untagged, even with a bubble's pane at +8 */
    put(drawer_mem[0], 8, bubble);
    words(0, 0x11, 0x22, 0x34);
    CHECK(tagged_text(P(drawer_mem[0])) == 0);
    /* packed with a non-bubble pane (the address reused): forgotten, untagged */
    pack_text(2, bubble);
    CHECK(tagged_text(P(drawer_mem[2])) == 1);
    pack_text(2, plain);
    CHECK(tagged_text(P(drawer_mem[2])) == 0);
    /* never packed, a null drawer: untagged, nothing read through the null */
    CHECK(tagged_text(P(drawer_mem[3])) == 0);
    CHECK(tagged_text(0) == 0);
    /* a picture drawer still works through its own pack: tagged, untagged after its words change, forgotten */
    pack(4, bubble);
    CHECK(tagged_pic(P(drawer_mem[4])) == 1);
    words(4, 0x11, 0x22, 0x35);
    CHECK(tagged_pic(P(drawer_mem[4])) == 0);
    words(4, 0x11, 0x22, 0x33);
    CHECK(tagged_pic(P(drawer_mem[4])) == 1);
    pack(4, plain);
    CHECK(tagged_pic(P(drawer_mem[4])) == 0);
    /* a picture drawer's +8 pane does not count either */
    put(drawer_mem[5], 8, bubble);
    CHECK(tagged_pic(P(drawer_mem[5])) == 0);
    pack_text(6, bubble);
    pack(7, bubble);
    CHECK(tagged_text(P(drawer_mem[6])) == 1 && tagged_pic(P(drawer_mem[7])) == 1);
    /* the text effects (kind 2): the drawer is [x1+8]; x0 is not read */
    uint8_t pane_mem[3][0x40] = {{0}};
    pack_text(8, bubble);
    put(pane_mem[0], 8, P(drawer_mem[8]));
    CHECK(tagged_effects(P(drawer_mem[9]), P(pane_mem[0])) == 1);   /* (x0 a drawer the pack never noted: not read) */
    CHECK(tagged_effects(0, P(pane_mem[0])) == 1);
    put(pane_mem[1], 8, P(drawer_mem[9]));   /* a pane whose [+8] was never noted */
    CHECK(tagged_effects(P(drawer_mem[8]), P(pane_mem[1])) == 0);   /* (x0 a noted drawer: not read either) */
    CHECK(tagged_effects(P(drawer_mem[8]), 0) == 0);   /* x1 = 0 */
    words(8, 0x11, 0x22, 0x36);   /* the words changed: untagged */
    CHECK(tagged_effects(0, P(pane_mem[0])) == 0);
    words(8, 0x11, 0x22, 0x33);
    CHECK(tagged_effects(0, P(pane_mem[0])) == 1);
    pack_text(8, plain);   /* forgotten */
    CHECK(tagged_effects(0, P(pane_mem[0])) == 0);
    /* nested: the effects' wrapper around a wrapped text draw: the inner one finds the flag set and leaves it set; after both it is clear */
    pack_text(8, bubble);
    pack_text(6, bubble);
    nested_inner_drawer = P(drawer_mem[6]);
    {
        Ctx c = {{0}};
        c.x[1] = P(pane_mem[0]);
        seen_in = -1, seen_after_inner = -1;
        hos_ui_world_draw(&c, nested_body, 2);
        CHECK(seen_in == 1 && seen_after_inner == 1);   /* (the outer tag stays on for the effect passes after the inner returns) */
        CHECK(hos_ui_tag_now == 0);
        /* ...the inner draw not a bubble's: the outer's tag still holds, and is cleared at the end */
        nested_inner_drawer = P(drawer_mem[3]);
        seen_in = -1, seen_after_inner = -1;
        hos_ui_world_draw(&c, nested_body, 2);
        CHECK(seen_in == 1 && seen_after_inner == 1 && hos_ui_tag_now == 0);
        /* ...and the outer not a bubble's, the inner is: tagged inside, clear after it */
        nested_inner_drawer = P(drawer_mem[6]);
        c.x[1] = P(pane_mem[1]);
        seen_in = -1, seen_after_inner = -1;
        hos_ui_world_draw(&c, nested_body, 2);
        CHECK(seen_in == 1 && seen_after_inner == 0 && hos_ui_tag_now == 0);
    }
    /* off: nothing is tagged while hos_ui_world_set(0) */
    hos_ui_world_set(0);
    CHECK(tagged_text(P(drawer_mem[6])) == 0 && tagged_pic(P(drawer_mem[7])) == 0);
    CHECK(tagged_effects(0, P(pane_mem[0])) == 0);
    puts("PASS");
    return 0;
}
"""


def test_decision(cc):
    with tempfile.TemporaryDirectory() as tmp:
        t = Path(tmp)
        (t / "hos.h").write_text(FAKE_HOS_H, encoding="utf-8")
        (t / "hos_ui_tag.c").write_text(read("host/hos_ui_tag.c"), encoding="utf-8")
        (t / "d.c").write_text(DECISION_TEST.replace("%%", "%"), encoding="utf-8")
        exe = t / "d"
        build = subprocess.run([cc, "-std=gnu11", "-Wall", "-Werror", "-O1", "-I", str(t), "-I", str(ROOT / "host"), "-I", str(ROOT / "gpu" / "render"),
                                str(t / "d.c"), "-o", str(exe)], text=True, capture_output=True)
        check(build.returncode == 0, "the decision test did not compile:\n" + build.stderr)
        run = subprocess.run([str(exe)], text=True, capture_output=True, timeout=30)
        check(run.returncode == 0 and "PASS" in run.stdout, "the decision test failed:\n" + run.stdout + run.stderr)


GATE_TEST = r'''
#include <stdio.h>
#include "%(root)s/gpu/vk/vk_world_gate.h"
#define CHECK(x) do { if (!(x)) { printf("FAIL line %%d: %%s\n", __LINE__, #x); return 1; } } while (0)
int main(void) {
    /* world_second_wanted(tag, nested, told, pre_retarget, mesh, indirect, has_target): only the tagged, plain, first-level draw
       with a HUD-free picture to go into is drawn a second time; each other input alone turns it off */
    CHECK(world_second_wanted(1, 0, 0, 0, 0, 0, 1));
    CHECK(!world_second_wanted(0, 0, 0, 0, 0, 0, 1));   /* not tagged */
    CHECK(!world_second_wanted(1, 1, 0, 0, 0, 0, 1));   /* inside the second draw already */
    CHECK(!world_second_wanted(1, 0, 1, 0, 0, 0, 1));   /* a draw told ahead, not drawn now */
    CHECK(!world_second_wanted(1, 0, 0, 1, 0, 0, 1));   /* pre-retarget */
    CHECK(!world_second_wanted(1, 0, 0, 0, 1, 0, 1));   /* a mesh draw */
    CHECK(!world_second_wanted(1, 0, 0, 0, 0, 1, 1));   /* an indirect draw */
    CHECK(!world_second_wanted(1, 0, 0, 0, 0, 0, 0));   /* no picture to draw into */
    /* world_ui_capture_wanted(tag, nested, pre_retarget, feature_on, motion_wanted, mesh, indirect, instances): a tagged piece
       gets a chain slot of its own (its own motion) only on the first draw, with the feature on and a frame generator wanting
       motion; an untagged blended draw, the repeat, pre-retarget, mesh, indirect and instanced draws get none */
    CHECK(world_ui_capture_wanted(1, 0, 0, 1, 1, 0, 0, 1));
    CHECK(world_ui_capture_wanted(1, 0, 0, 1, 1, 0, 0, 0));
    CHECK(!world_ui_capture_wanted(0, 0, 0, 1, 1, 0, 0, 1));   /* not tagged: an untagged blended draw gets none */
    CHECK(!world_ui_capture_wanted(1, 1, 0, 1, 1, 0, 0, 1));   /* the world_second_on repeat */
    CHECK(!world_ui_capture_wanted(1, 0, 1, 1, 1, 0, 0, 1));   /* pre-retarget */
    CHECK(!world_ui_capture_wanted(1, 0, 0, 0, 1, 0, 0, 1));   /* RX_VK_FG_WORLD_HUD=0: off */
    CHECK(!world_ui_capture_wanted(1, 0, 0, 1, 0, 0, 0, 1));   /* no frame generator wants motion */
    CHECK(!world_ui_capture_wanted(1, 0, 0, 1, 1, 1, 0, 1));   /* mesh */
    CHECK(!world_ui_capture_wanted(1, 0, 0, 1, 1, 0, 1, 1));   /* indirect */
    CHECK(!world_ui_capture_wanted(1, 0, 0, 1, 1, 0, 0, 2));   /* instanced */
    /* world_ui_piece_drawn(piece, inputs, present): the piece is of the inputs' frame; the present's counter only
       bounds the inputs' age (fsr3_inputs::take: at most one frame) */
    CHECK(world_ui_piece_drawn(100, 100, 101));   /* the default order: texture_frame() ran before the generator records */
    CHECK(world_ui_piece_drawn(100, 100, 100));   /* RX_VK_SHOT_MADE: recorded inside the frame */
    CHECK(!world_ui_piece_drawn(99, 100, 101));   /* the frame before's piece against this frame's inputs */
    CHECK(!world_ui_piece_drawn(99, 100, 100));
    CHECK(!world_ui_piece_drawn(101, 100, 101));  /* a piece of the frame after the inputs */
    CHECK(!world_ui_piece_drawn(100, 100, 102));  /* the inputs two frames old: past take's rule */
    CHECK(!world_ui_piece_drawn(100, 100, 99));   /* from the future */
    puts("PASS");
    return 0;
}
'''

# the recorders' tag_to / tag_sync, as production has them, compiled against stubs
TAG_HARNESS = r'''
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "%(root)s/host/hos_ui_tag.h"
#define nvn_cmd stub_cmd   /* (the header's own nvn_cmd is not the recorder's) */
_Thread_local int hos_ui_tag_now;
volatile int hos_ui_tag_ever;
%(rec)s
typedef struct { cmd_rec rec; uint64_t hw_used; uint8_t buf[4096]; uint32_t used; } nvn_cmd;
static cmd_rec *cmd_host(nvn_cmd *o) { return &o->rec; }
static uint8_t *cmd_alloc(nvn_cmd *o, uint32_t n) { uint8_t *p = o->buf + o->used; o->used += n; o->hw_used += n; return p; }
%(fns)s
#define CHECK(x) do { if (!(x)) { printf("FAIL line %%d: %%s\n", __LINE__, #x); return 1; } } while (0)
static void draw(nvn_cmd *o, int sync) {   /* (a draw record, after the tag when the recorder syncs) */
    if (sync) tag_sync(o);
    uint8_t *p = cmd_alloc(o, 16);
    memset(p, 0xd7, 16);
}
int main(void) {
    /* off: the flag is never set, so the stream is the one without the call at all, byte for byte */
    nvn_cmd a, b;
    memset(&a, 0, sizeof a), memset(&b, 0, sizeof b);
    hos_ui_tag_ever = 0, hos_ui_tag_now = 0;
    for (int i = 0; i < 50; i++) draw(&a, 1), draw(&b, 0);
    CHECK(a.used == 800 && a.used == b.used && memcmp(a.buf, b.buf, a.used) == 0 && a.hw_used == b.hw_used);
    hos_ui_tag_now = 1;   /* (the thread's flag up, but nothing ever tagged on the session's side: still nothing) */
    memset(&a, 0, sizeof a);
    for (int i = 0; i < 5; i++) draw(&a, 1);
    CHECK(a.used == 80);
    /* ever, flag down: still nothing */
    hos_ui_tag_ever = 1, hos_ui_tag_now = 0;
    memset(&a, 0, sizeof a);
    for (int i = 0; i < 5; i++) draw(&a, 1);
    CHECK(a.used == 80);
    /* on: a record before the first tagged draw, none while it stays, one when it ends; hw_used does not count them */
    memset(&a, 0, sizeof a);
    draw(&a, 1);
    hos_ui_tag_now = 1;
    draw(&a, 1), draw(&a, 1);
    hos_ui_tag_now = 0;
    draw(&a, 1);
    CHECK(a.used == 4 * 16 + 2 * HOS_UI_TAG_BYTES);
    CHECK(a.hw_used == 4 * 16);
    uint32_t tag = 9;
    CHECK(hos_ui_tag_parse(a.buf + 16, &tag) && tag == 1);
    CHECK(hos_ui_tag_parse(a.buf + 16 + HOS_UI_TAG_BYTES + 32, &tag) && tag == 0);
    /* tag_to(o, 0) (EndRecording, a called recording) ends a tagged recording untagged, and a new one starts untagged */
    hos_ui_tag_now = 1;
    memset(&a, 0, sizeof a);
    draw(&a, 1);
    CHECK(a.rec.tag == 1);
    tag_to(&a, 0);
    CHECK(a.rec.tag == 0);
    puts("PASS");
    return 0;
}
'''


def native_fns(native):
    start = native.index("static void tag_to(nvn_cmd *o, int now) {")
    end = native.index("\n}\n", native.index("static inline void tag_sync(nvn_cmd *o) {")) + 3
    return native[start:end]


def test_tag_recorders(cc):
    native = read("host/nvn_native.c")
    rec = re.search(r"^typedef struct \{ uint64_t owner; uint8_t \*seg, \*cur, \*end; int tag; \} cmd_rec;", native, re.M)
    check(rec, "cmd_rec is not the one the harness stubs around")
    fns = native_fns(native)
    check("hos_ui_tag_emit(" in fns, "tag_to does not use the shared record helper")
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "t.c"
        src.write_text(TAG_HARNESS % {"root": ROOT.as_posix(), "rec": rec.group(0), "fns": fns}, encoding="utf-8")
        exe = Path(tmp) / "t"
        build = subprocess.run([cc, "-std=gnu11", "-Wall", "-Werror", "-O1", "-I", str(ROOT / "gpu" / "render"), str(src), "-o", str(exe)],
                               text=True, capture_output=True)
        check(build.returncode == 0, "the recorder harness did not compile:\n" + build.stderr)
        run = subprocess.run([str(exe)], text=True, capture_output=True, timeout=30)
        check(run.returncode == 0 and "PASS" in run.stdout, "the recorder harness failed:\n" + run.stdout + run.stderr)
    # the two places a recording ends untagged
    for fn_head in ("NV(nvnCommandBufferEndRecording)", "static void inline_recording("):
        check(fn_head in native, fn_head + " is gone")
    end_body = native[native.index("NV(nvnCommandBufferEndRecording)"):]
    check("tag_to(o, 0);" in end_body[:end_body.index("\n}\n")], "EndRecording does not end the tag")
    inl = native[native.index("static void inline_recording("):]
    check("tag_to(o, 0);" in inl[:inl.index("\n}\n")], "a called recording does not end untagged")


def test_gate(cc):
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "g.c"
        src.write_text(GATE_TEST % {"root": ROOT.as_posix()}, encoding="utf-8")
        exe = Path(tmp) / "g"
        build = subprocess.run([cc, "-std=gnu11", "-Wall", "-Werror", "-O1", str(src), "-o", str(exe)], text=True, capture_output=True)
        check(build.returncode == 0, "the gate test did not compile:\n" + build.stderr)
        run = subprocess.run([str(exe)], text=True, capture_output=True, timeout=30)
        check(run.returncode == 0 and "PASS" in run.stdout, "the gate test failed:\n" + run.stdout + run.stderr)
    # production calls exactly this function, with these inputs, in this order
    draw = read("gpu/vk/vk_draw.cpp")
    call = ("if (world_second_wanted(wtag, world_second_on, told, pre_retarget_on, d.mesh != 0, d.indirect != 0, "
            "at.n == 1 && at.color[0])) {")
    check(draw.count(call) == 1, "the second draw's condition is not the shared gate with its full input list")
    check("const bool pre_now = !told && !world_second_on && at.n && at.color[0] && temporal_pre_point(" in draw,
          "the upscaler's pre-composite point is not left alone by the second draw (pre_now needs !world_second_on)")
    check('#include "vk_world_gate.h"' in draw, "vk_draw.cpp does not include the gate")
    # the captured piece is asked through the shared gate, with the tag, the repeat and pre-retarget
    check("world_ui_capture_wanted(s.ui_tag != 0, world_second_on," in draw and draw.count("k.ui = true;") == 1,
          "push_capture's UI piece is not asked through world_ui_capture_wanted with the tag")
    check("world_tagged" not in draw and "world_key" not in draw and "RX_VK_FG_WORLD_KEYS" not in draw,
          "the draw still has the shader-key fallback (PR 1 is speech bubbles, tagged by the host only)")
    check("const bool wtag = s.ui_tag != 0;" in draw, "the second draw's tag is not the host's tag alone")


def test_gate_bites(cc):
    """The predicate's test fails on a header that tests the present's counter, or that has no piece stamp compare"""
    gate = read("gpu/vk/vk_world_gate.h")
    good = "return piece == inputs && present >= inputs && present - inputs <= 1;"
    check(good in gate, "world_ui_piece_drawn is not the one the test knows")
    for name, bad in (("the present's counter again", "return piece == present && present >= inputs && present - inputs <= 1;"),
                      ("no piece stamp compare", "return present >= inputs && present - inputs <= 1;"),
                      ("no age bound", "return piece == inputs;")):
        with tempfile.TemporaryDirectory() as tmp:
            (Path(tmp) / "gpu" / "vk").mkdir(parents=True)
            (Path(tmp) / "gpu" / "vk" / "vk_world_gate.h").write_text(gate.replace(good, bad), encoding="utf-8")
            src = Path(tmp) / "g.c"
            src.write_text(GATE_TEST % {"root": Path(tmp).as_posix()}, encoding="utf-8")
            exe = Path(tmp) / "g"
            build = subprocess.run([cc, "-std=gnu11", "-Wall", "-Werror", "-O1", str(src), "-o", str(exe)], text=True, capture_output=True)
            check(build.returncode == 0, "the mutated gate test did not compile (%s):\n%s" % (name, build.stderr))
            run = subprocess.run([str(exe)], text=True, capture_output=True, timeout=30)
            check(run.returncode != 0 and "FAIL line" in run.stdout, "the gate test stays green on a header with %s" % name)


def read(path):
    return (ROOT / path).read_text(encoding="utf-8")


def test_wiring():
    nvn = read("gpu/render/rx_nvn.h")
    check(re.search(r"NOP_CLEAR_BUF,[^\n]*\n\s*NOP_UI_TAG,[^\n]*\n\s*NOP_COUNT_", nvn), "NOP_UI_TAG is not the last op before NOP_COUNT_")
    native = read("host/nvn_native.c")
    check('#include "hos_ui_tag.h"' in native, "the NVN recorders do not include the tag's header")
    for fn in ("nvnCommandBufferDrawArrays", "nvnCommandBufferDrawArraysInstanced"):
        body = native[native.index("NV(%s)" % fn):]
        body = body[:body.index("\n}\n")]
        check("tag_sync(" in body, "%s does not write the tag" % fn)
    body = native[native.index("static void draw_idx("):]
    check("tag_sync(" in body[:body.index("\n}\n")], "draw_idx does not write the tag")
    check(native.count("hos_ui_tag_ever") >= 1, "the recorders do not skip the tag while it never ran")
    replay = read("gpu/vk/vk_replay.cpp")
    check(len(re.findall(r"case NOP_UI_TAG:", replay)) >= 3, "the replay does not list NOP_UI_TAG in its neutral lists and its switch")
    check("ui_tag = 0" in replay, "the replay does not reset the tag at NOP_BEGIN")
    state = read("gpu/vk/vk_state.h")
    check("ui_tag" in state, "NvnState does not hold the tag")
    webgpu = read("gpu/render/rx_nvn.cpp")
    check("case NOP_UI_TAG:" in webgpu, "the WebGPU replay does not ignore NOP_UI_TAG explicitly")
    api = read("gpu/vk/vk_api.h")
    check("void (*ui_world)(int on);" in api and int(api.split("#define MKWVK_API_VERSION ", 1)[1].split()[0]) >= 26,
          "the host's ui_world is not in the API at version 26 or later")
    check("hos_ui_world_set" in read("host/rx_backend.c"), "the host does not give the renderer ui_world")
    draw = read("gpu/vk/vk_draw.cpp")
    check("s.ui_tag" in draw and "framegen_world_target(at.color[0]" in draw and "world_second_on" in draw,
          "the draw does not gate the second draw on the tag and the HUD-free picture")
    check("!world_second_on" in draw and draw.count("!world_second_on") >= 2, "the second draw does not leave descriptor reuse off")
    fg = read("gpu/vk/vk_framegen.cpp")
    check("RX_VK_FG_WORLD_HUD" in fg, "RX_VK_FG_WORLD_HUD is not read")
    check("VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT" in fg[fg.index("void framegen_hud_before(VkCommandBuffer cmd, Texture* picture, uint32_t level) {"):],
          "the HUD-free copy cannot be drawn into")
    # ((Triforce, 12-05) by the switch alone: the copy is made for NVIDIA DLSS frame generation's picture without the HUD too,
    # and kept when the row moves to AMD FSR 3.1, whose bubbles' second draw renders into it)
    check("(framegen_world_hud_switch() ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0u)" in fg,
          "the HUD-free copy takes the colour-attachment usage with the option off, or only while FSR 3.1 makes the frames")
    check(len(re.findall(r"VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT", fg[fg.index("void framegen_hud_before(VkCommandBuffer cmd, Texture* picture, uint32_t level) {"):][:6000])) == 1,
          "the colour-attachment usage is asked for in more than one place")
    check("world_ui_note_second();" in draw and "world_ui_note_tagged();" in draw and "void world_ui_note_second()" in fg,
          "the replay does not count tagged and second draws")
    uitag = read("host/hos_ui_tag.c")
    check(uitag.count("count_note(") >= 3, "the host does not count packed pictures and tagged draws")
    check("host->ui_world(" in fg, "the renderer does not tell the host when frames are made")


def guard_pins(draw, fg):
    """The three guards that keep the world HUD off everything else: returns the messages of those that are broken"""
    bad = []
    on = fg[fg.index("bool framegen_world_hud_on() {"):]
    on = on[:on.index("\n}\n")]
    # ((Triforce, 12-05) the switch read in framegen_world_hud_switch, which the HUD-free copy's usage asks too)
    sw = fg[fg.index("static bool framegen_world_hud_switch() {"):]
    sw = sw[:sw.index("\n}\n")]
    if ('getenv("RX_VK_FG_WORLD_HUD")' not in sw or "return !(e && *e && atoi(e) == 0);" not in sw or "return want;" not in sw
            or "return framegen_world_hud_switch() && framegen_on() && (fsr3fi::frames_wanted() || framegen_ngx_makes());" not in on):
        bad.append("framegen_world_hud_on is not default-on, off at RX_VK_FG_WORLD_HUD=0, and tied to frames being made")
    if "const bool sig_walked = sig_mode && p.push && !dump_on() && !pre_retarget_on && !world_second_on && desc_sig_walk(s, p, sig);" not in draw:
        bad.append("the second draw is not kept out of the descriptor signature walk (sig_walked needs !world_second_on)")
    if "desc_keep::Prog* const kp = keep && desc_keep_mode() && !dump_on() && !pre_retarget_on && !world_second_on" not in draw:
        bad.append("the second draw is not kept out of the per-binding reuse (kp needs !world_second_on)")
    return bad


def test_guard_pins():
    draw, fg = read("gpu/vk/vk_draw.cpp"), read("gpu/vk/vk_framegen.cpp")
    check(not guard_pins(draw, fg), "; ".join(guard_pins(draw, fg)))
    # the pins bite: each broken guard is reported
    check(len(guard_pins(draw.replace("!pre_retarget_on && !world_second_on && desc_sig_walk(", "!pre_retarget_on && desc_sig_walk("), fg)) == 1,
          "the sig_walked pin stays quiet without !world_second_on")
    check(len(guard_pins(draw.replace("!pre_retarget_on && !world_second_on\n", "!pre_retarget_on\n"), fg)) == 1,
          "the descriptor reuse pin stays quiet without !world_second_on")
    check(len(guard_pins(draw, fg.replace("atoi(e) == 0", "atoi(e) != 0"))) == 1, "the switch pin stays quiet on a flipped =0")
    ON = "return framegen_world_hud_switch() && framegen_on() && (fsr3fi::frames_wanted() || framegen_ngx_makes());"
    check(len(guard_pins(draw, fg.replace(ON, "return framegen_world_hud_switch() && (fsr3fi::frames_wanted() || framegen_ngx_makes());"))) == 1,
          "the switch pin stays quiet without framegen_on")
    check(len(guard_pins(draw, fg.replace(ON, "return framegen_world_hud_switch() && framegen_on();"))) == 1,
          "the switch pin stays quiet without the frames-made condition")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cc", default="gcc")
    args = ap.parse_args()
    test_patches()
    test_sites()
    test_logic(args.cc)
    test_drawers(args.cc)
    test_decision(args.cc)
    test_gate(args.cc)
    test_gate_bites(args.cc)
    test_tag_recorders(args.cc)
    test_wiring()
    test_guard_pins()
    print("PASS: the world UI's patches, sites, marker, gate and wiring")


if __name__ == "__main__":
    main()
