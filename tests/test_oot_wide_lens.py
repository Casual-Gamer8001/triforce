"""A picture narrower than 16:9 shows the whole 16:9 view and more above and below, never less at the sides
(host/oot_wide_lens.h, host/oot_fov.c).

The game was made for 16:9: its cameras' own ratio is 16:9 and their angle the vertical one. nx2/oot_wide.py gives every
16:9 camera the picture's ratio; on a wider picture that keeps the 16:9 view's height and adds at the sides, but on a
narrower one (16:10, 4:3) it kept the height too and cut off the 16:9 view's sides. Now the camera update's lens site
(nx2/oot_patches.py patch_fov, host/oot_fov.c hos_oot_fov) opens the angle on a narrower picture so the 16:9 view's width
is kept: tan(angle' / 2) = tan(angle / 2) x (16:9 / ratio), for every camera whose own ratio is 16:9 (play, conversations,
cutscenes), after the Field of view row.

This runs, without the game, a model of the camera update's projection block (f_804e48c0 from the lens label to the ratio's
store: the angle's load, the half angle, the angle and its half angle's sine, cosine and tangent into the projection, the
camera's ratio with nx2/oot_wide.py's ratio site after its load), with patch_fov putting the hook in as the build does and
host/oot_fov.c compiled as it is, over a guest memory of the game's camera manager. It checks:

- 16:9 and wider pictures (and the row at 100%): the game's angle, bit for bit, and the hook reads nothing;
- 16:10, 4:3 and 5:4: the projection's horizontal extent is the 16:9 view's, its vertical one 16:9 / ratio times taller; the
  16:9 view's corners are drawn at the picture's sides, inside it top and bottom; what the game culls by (the projection's
  cached tangent and ratio, and its angle) is that same opened view; the shape the Lens of Truth's eye measures from the
  projection (gpu/vk/eden/shader_recompiler/ir_opt/lens_eye_pass.h, P11 / P00) is still the picture's;
- the Field of view row is the 16:9 view's: at a row value a narrower picture shows a 16:9 picture's width at that value;
- an event's camera and another 16:9 camera are opened (not scaled by the row), a camera of another ratio (a portrait) and
  an angle that is not one keep the game's;
- the camera's own angle is never written (the hook only changes the register the projection is made from, so the camera's
  wall clearance keeps the game's): host/oot_fov.c stores nothing in the game's memory;
- the help: the menu's Aspect ratio and Field of view rows say a narrower screen adds above and below, and the launcher's
  copy is the menu's.

python -I -B tests/test_oot_wide_lens.py [--cc gcc]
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

RATIO_SITE = 0x4c5334   # (ldr s0, [x19, #0x140]: the camera's ratio, copied into the projection the renderer reads)

# (f_804e48c0 from the lens label to the ratio's store, build e0f3ccfa, as the lift writes it: the projection is x20, from the
# camera's views (+0x18) at +16; near +308 and far +312 into +152 and +156; the angle (+316) into +160 and the half angle's sine,
# cosine and tangent into +164, +168 and +172 (f_85751760, f_8574b240, f_8575c7f0); the camera's ratio (+320) into +176)
LIFTED = (
    '#include "a64.h"\n'
    "void f_804e48c0(Ctx *__restrict A64_NOESC c) {\n"
    + oot_patches.FOV_LABEL +
    "    c->x[8]=recomp_load64(c,c->x[19] + 24);\n"
    "    c->x[20]=recomp_load64(c,c->x[8] + 16);\n"
    "    a64_vset64(c->vreg[1],0x3f000000ULL);\n"
    "    { { uint64_t _v=recomp_load32(c,(c->x[19]+308ULL)); a64_vset64(c->vreg[0],_v); } }\n"
    "    { { uint64_t _v=0; memcpy(&_v,&c->vreg[0][0],4); recomp_store32(c,(c->x[20]+152ULL),_v); } }\n"
    "    { { uint64_t _v=recomp_load32(c,(c->x[19]+312ULL)); a64_vset64(c->vreg[0],_v); } }\n"
    "    { { uint64_t _v=0; memcpy(&_v,&c->vreg[0][0],4); recomp_store32(c,(c->x[20]+156ULL),_v); } }\n"
    + oot_patches.FOV_LOAD +
    "    A64_MARK((c->x[20] + (uint64_t)(int64_t)(8)), 152);\n"
    + oot_patches.FOV_NEXT + "_z=(_a^_b)&0x80000000ULL;\n"
    "    _v=a64_fpx_mul32_fma32(c,_a,_b,_z);\n"
    "    a64_vset64(c->vreg[8],_v);}\n"
    "    { { uint64_t _v=0; memcpy(&_v,&c->vreg[0][0],4); recomp_store32(c,(c->x[20]+160ULL),_v); } }\n"
    "    { float _a,_b,_r; memcpy(&_a,&c->vreg[8][0],4); (void)_b; _r = _a; a64_vset64(c->vreg[0],0); memcpy(&c->vreg[0][0],&_r,4); }\n"
    "c->x[30] = 0x804e530cULL; f_85751760(c);\n"
    "    { { uint64_t _v=0; memcpy(&_v,&c->vreg[0][0],4); recomp_store32(c,(c->x[20]+164ULL),_v); } }\n"
    "    { float _a,_b,_r; memcpy(&_a,&c->vreg[8][0],4); (void)_b; _r = _a; a64_vset64(c->vreg[0],0); memcpy(&c->vreg[0][0],&_r,4); }\n"
    "c->x[30] = 0x804e5318ULL; f_8574b240(c);\n"
    "    { { uint64_t _v=0; memcpy(&_v,&c->vreg[0][0],4); recomp_store32(c,(c->x[20]+168ULL),_v); } }\n"
    "    { float _a,_b,_r; memcpy(&_a,&c->vreg[8][0],4); (void)_b; _r = _a; a64_vset64(c->vreg[0],0); memcpy(&c->vreg[0][0],&_r,4); }\n"
    "c->x[30] = 0x804e5324ULL; f_8575c7f0(c);\n"
    "    { { uint64_t _v=0; memcpy(&_v,&c->vreg[0][0],4); recomp_store32(c,(c->x[20]+172ULL),_v); } }\n"
    "    { { uint64_t _v=recomp_load32(c,(c->x[19]+320ULL)); a64_vset64(c->vreg[0],_v); } }\n"
    "    RATIO_SITE_C\n"
    "    { { uint64_t _v=0; memcpy(&_v,&c->vreg[0][0],4); recomp_store32(c,(c->x[20]+176ULL),_v); } }\n"
    "}\n"
)

HEAD = '#include "%s"\n' % (ROOT / "gpu/vk/vk_api.h").as_posix() + r'''#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct { uint64_t x[32]; uint64_t vreg[32][2]; } Ctx;
#define A64_NOESC
#define A64_MARK(a, n) ((void)(a), (void)(n))
static int fails, hook_loads, in_hook;
#define CHECK(cond, ...) do { if (!(cond)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* (the game's memory: the cameras and their projections, and the singletons' page) */
#define LOW 0x10000000ull
#define HIGH 0x84c00000ull
static unsigned char low[0x10000], high[0x100000];
static unsigned char *at(uint64_t a, unsigned n) {
    if (a >= LOW && a + n <= LOW + sizeof low) return low + (a - LOW);
    if (a >= HIGH && a + n <= HIGH + sizeof high) return high + (a - HIGH);
    return NULL;
}
static uint64_t recomp_load32(Ctx *c, uint64_t a) {
    (void)c; hook_loads += in_hook; uint32_t v = 0; unsigned char *p = at(a, 4); if (p) memcpy(&v, p, 4); return v;
}
static uint64_t recomp_load64(Ctx *c, uint64_t a) {
    (void)c; hook_loads += in_hook; uint64_t v = 0; unsigned char *p = at(a, 8); if (p) memcpy(&v, p, 8); return v;
}
/* (the model's stores: host/oot_fov.c may use none, so a call of the hook that tried would not be the lifted block's) */
static void recomp_store32(Ctx *c, uint64_t a, uint64_t v) {
    (void)c; if (in_hook) { fails++; printf("FAIL: the hook wrote the game's memory at %#llx\n", (unsigned long long)a); }
    uint32_t u = (uint32_t)v; unsigned char *p = at(a, 4); if (p) memcpy(p, &u, 4);
}
static void a64_vset64(uint64_t *d, uint64_t v) { d[0] = v; d[1] = 0; }
static uint64_t a64_fpx_mul32_fma32(Ctx *c, uint64_t a, uint64_t b, uint64_t z) {
    (void)c; (void)z; float x, y; uint32_t ua = (uint32_t)a, ub = (uint32_t)b; memcpy(&x, &ua, 4); memcpy(&y, &ub, 4);
    const float r = x * y; uint32_t u; memcpy(&u, &r, 4); return u;
}
static float s0(Ctx *c) { float f; memcpy(&f, c->vreg[0], 4); return f; }
static void s0_put(Ctx *c, float f) { uint32_t u; memcpy(&u, &f, 4); a64_vset64(c->vreg[0], u); }
static void f_85751760(Ctx *c) { s0_put(c, sinf(s0(c))); }   /* (sinf) */
static void f_8574b240(Ctx *c) { s0_put(c, cosf(s0(c))); }   /* (cosf) */
static void f_8575c7f0(Ctx *c) { s0_put(c, tanf(s0(c))); }   /* (tanf) */

volatile float hos_wide_ratio;
static int row_fov = 100;
int rx_option(int id, int otherwise) { return id == HOS_OPT_FOV ? row_fov : otherwise; }
static void counted_fov(Ctx *c, uint64_t camera);   /* (MAIN's: the hook with its loads counted) */
'''

MAIN = r'''
static void put32(uint64_t a, uint32_t v) { memcpy(at(a, 4), &v, 4); }
static void put64(uint64_t a, uint64_t v) { memcpy(at(a, 8), &v, 8); }
static void putf(uint64_t a, float f) { memcpy(at(a, 4), &f, 4); }
static float getf(uint64_t a) { float f; memcpy(&f, at(a, 4), 4); return f; }
static uint32_t bits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

/* (a camera of the game's: its views at +0x18, the view (a sead::LookAtCamera) at +8 of them and the projection at +16; its
   near, far, angle and ratio at +308 to +320) */
#define CAMERA(k) (LOW + 0x1000 * (uint64_t)(k))
static void camera_made(int k, float angle, float ratio) {
    const uint64_t cam = CAMERA(k), views = cam + 0x400, view = cam + 0x500, proj = cam + 0x600;
    put64(cam + 0x18, views), put64(views + 8, view), put64(views + 16, proj), put64(view, 0x84c18a88ull);
    putf(cam + 308, 0.1f), putf(cam + 312, 10000.0f), putf(cam + 316, angle), putf(cam + 320, ratio);
}
/* (CameraMgr: camera 0 gives the view of play; the event manager, playing or not) */
static void world(int playing) {
    const uint64_t manager = LOW + 0x9000, cameras = LOW + 0x9100, events = LOW + 0x9200;
    put64(0x84ca6bc0ull, LOW + 0x8ff0), put64(LOW + 0x8ff0, manager), put32(manager + 32, 2), put64(manager + 40, cameras);
    put64(cameras, CAMERA(1)), put64(cameras + 8, CAMERA(2));
    put64(CAMERA(1) + 120, CAMERA(1) + 0x500), put64(CAMERA(2) + 120, CAMERA(2) + 0x500);
    put64(0x84c9e090ull, LOW + 0x91f0), put64(LOW + 0x91f0, events), put64(events + 104, (uint64_t)playing);
}

/* the hook, its loads counted (nx2/oot_patches.py's call in the model is made this one's) */
void hos_oot_fov(Ctx *c, uint64_t camera);
static void counted_fov(Ctx *c, uint64_t camera) { in_hook = 1; hos_oot_fov(c, camera); in_hook = 0; }

typedef struct { float angle, sine, cosine, tangent, ratio; int loads; } Proj;
static Proj update(int k) {
    Ctx c;
    memset(&c, 0, sizeof c);
    c.x[19] = CAMERA(k);
    hook_loads = 0;
    f_804e48c0(&c);
    const uint64_t proj = CAMERA(k) + 0x600;
    return (Proj){getf(proj + 160), getf(proj + 164), getf(proj + 168), getf(proj + 172), getf(proj + 176), hook_loads};
}
static int near_rel(double a, double b, double tol) { return fabs(a - b) <= tol * fabs(b); }

int main(void) {
    const float game = 16.0f / 9.0f;
    const float angles[] = {0.7853982f, 0.8726646f, 1.0471976f, 0.4f, 1.4f};
    world(0);

    /* 16:9 (no picture set) and wider: the game's own angle, bit for bit, and nothing read */
    const float wider[] = {0.0f, 64.0f / 27.0f, 3440.0f / 1440.0f, 32.0f / 9.0f, 48.0f / 9.0f};
    for (unsigned w = 0; w < sizeof wider / sizeof *wider; w++)
        for (unsigned i = 0; i < sizeof angles / sizeof *angles; i++) {
            hos_wide_ratio = wider[w];
            camera_made(1, angles[i], game);
            const Proj p = update(1);
            CHECK(bits(p.angle) == bits(angles[i]), "%g: the game's angle %g, drawn at %g", wider[w], angles[i], p.angle);
            CHECK(p.loads == 0, "%g: at 100%% the hook reads nothing (%d loads)", wider[w], p.loads);
            CHECK(bits(p.ratio) == bits(wider[w] > 0.0f ? wider[w] : game), "%g: the picture's ratio", wider[w]);
            /* (the 16:9 view's corners: at the picture's top and bottom, inside it at the sides) */
            const float t = tanf(angles[i] * 0.5f);
            CHECK(near_rel(p.tangent, t, 1e-6), "%g: the tangent culling reads is the game's", wider[w]);
            CHECK(game / p.ratio <= 1.0f + 1e-6f, "%g: the 16:9 view's sides inside the picture", wider[w]);
        }

    /* narrower: the 16:9 view's whole width, and more above and below */
    const float narrower[] = {1.6f, 2304.0f / 1440.0f, 1280.0f / 800.0f, 4.0f / 3.0f, 1920.0f / 1440.0f, 1.25f, 1.5f};
    for (unsigned w = 0; w < sizeof narrower / sizeof *narrower; w++)
        for (unsigned i = 0; i < sizeof angles / sizeof *angles; i++) {
            const float r = narrower[w], a = angles[i], t = tanf(a * 0.5f);
            hos_wide_ratio = r;
            camera_made(1, a, game);
            const Proj p = update(1);
            CHECK(bits(p.ratio) == bits(r), "%g: the cameras take the picture's ratio", r);
            CHECK(near_rel(p.tangent * p.ratio, t * game, 1e-5), "%g, %g: across %g, the 16:9 view's %g", r, a,
                  p.tangent * p.ratio, t * game);
            CHECK(near_rel(p.tangent, t * game / r, 1e-5) && p.tangent > t, "%g, %g: %g up and down, 16:9 / ratio times taller",
                  r, a, p.tangent);
            /* (what the game culls by: the cached tangent and ratio, and the angle itself, is the view it draws) */
            CHECK(near_rel(tanf(p.angle * 0.5f), p.tangent, 1e-5), "%g: the angle stored is the opened one", r);
            CHECK(near_rel(p.sine / p.cosine, p.tangent, 1e-5), "%g: its sine and cosine are the opened angle's", r);
            /* (the 16:9 view's corners at 1 m: drawn at the picture's sides, inside it above and below) */
            const double P00 = 1.0 / ((double)p.tangent * p.ratio), P11 = 1.0 / p.tangent;
            const double cx = t * game * P00, cy = t * P11;
            CHECK(fabs(cx - 1.0) < 1e-5, "%g: the 16:9 view's side at the picture's (%g)", r, cx);
            /* (the shape the Lens of Truth's eye takes from the projection, P11 / P00: gpu/vk/eden/.../lens_eye_pass.h) */
            CHECK(near_rel(P11 / P00, r, 1e-5), "%g: the Lens of Truth's eye still measures the picture's shape (%g)", r, P11 / P00);
            CHECK(near_rel(cy, r / game, 1e-5) && cy < 1.0, "%g: the 16:9 view's top inside the picture (%g)", r, cy);
            /* (a point at the picture's top edge, the band the narrower picture adds: inside the frustum the game culls by) */
            const double top_y = 1.0 / P11, z = 1.0;
            CHECK(fabs(top_y) <= p.tangent * z * (1.0 + 1e-6) && t * z < top_y, "%g: the added band is drawn and not culled", r);
            /* (the camera's own angle and ratio as the game wrote them) */
            CHECK(bits(getf(CAMERA(1) + 316)) == bits(a) && bits(getf(CAMERA(1) + 320)) == bits(game), "%g: the camera's own", r);
        }

    /* the Field of view row is the 16:9 view's: a narrower picture at a row value shows a 16:9 picture's width at that value */
    const int rows[] = {50, 75, 90, 120, 150};
    const float shapes[] = {1.6f, 4.0f / 3.0f, 1.25f, 1.5f};
    for (unsigned k = 0; k < sizeof rows / sizeof *rows; k++)
        for (unsigned w = 0; w < sizeof shapes / sizeof *shapes; w++) {
            const float r = shapes[w];
            row_fov = rows[k];
            hos_wide_ratio = 0.0f;
            camera_made(1, 0.8726646f, game);
            const Proj frame = update(1);
            hos_wide_ratio = r;
            camera_made(1, 0.8726646f, game);
            const Proj deck = update(1);
            CHECK(near_rel(deck.tangent * deck.ratio, frame.tangent * game, 1e-5), "row %d at %g: the 16:9 view's width", rows[k], r);
            CHECK(near_rel(deck.tangent, frame.tangent * game / r, 1e-5), "row %d at %g: and more above and below", rows[k], r);
        }
    row_fov = 75;
    hos_wide_ratio = 4.0f / 3.0f;
    camera_made(1, 0.8726646f, game);
    {
        const Proj p = update(1);
        CHECK(near_rel(p.tangent, tanf(0.8726646f * 0.5f), 0.04), "4:3 at 75%%: about the closer view 4:3 had before (%g)", p.tangent);
    }
    row_fov = 90;
    hos_wide_ratio = 1.6f;
    camera_made(1, 0.8726646f, game);
    {
        const Proj p = update(1);
        CHECK(near_rel(p.tangent, tanf(0.8726646f * 0.5f), 0.02), "16:10 at 90%%: about the closer view 16:10 had before (%g)", p.tangent);
    }

    /* an event's camera and another 16:9 camera: opened, the row not applied; a portrait's and a non-angle: the game's */
    row_fov = 150;
    hos_wide_ratio = 1.6f;
    world(1);
    camera_made(1, 0.8f, game);
    {
        const Proj p = update(1);
        CHECK(near_rel(p.tangent, tanf(0.4f) * game / 1.6f, 1e-5), "an event plays: opened, no row (%g)", p.tangent);
    }
    world(0);
    camera_made(2, 0.8f, game);
    {
        const Proj p = update(2);
        CHECK(near_rel(p.tangent, tanf(0.4f) * game / 1.6f, 1e-5), "another 16:9 camera: opened, no row (%g)", p.tangent);
    }
    camera_made(1, 0.8f, game);
    {
        const Proj p = update(1);
        CHECK(near_rel(p.tangent * p.ratio, tanf(0.6f) * game, 1e-5), "the view of play: the row's 150%%, then opened (%g)", p.tangent);
    }
    row_fov = 100;
    const float portraits[] = {1.0f, 0.75f, 2.0f, 1.7f};
    for (unsigned i = 0; i < 4; i++) {
        camera_made(2, 0.8f, portraits[i]);
        const Proj p = update(2);
        CHECK(bits(p.angle) == bits(0.8f) && bits(p.ratio) == bits(portraits[i]), "a camera of ratio %g keeps its angle and ratio", portraits[i]);
    }
    const float nonangles[] = {0.0f, -1.0f, 3.2f, 3.1415927f, INFINITY, NAN};
    for (unsigned i = 0; i < sizeof nonangles / sizeof *nonangles; i++) {
        camera_made(1, nonangles[i], game);
        const Proj p = update(1);
        CHECK(bits(p.angle) == bits(nonangles[i]), "not an angle (%g): left", nonangles[i]);
    }
    /* (the rule alone: oot_wide_lens.h) */
    CHECK(oot_wide_taller(0.0f) == 1.0f && oot_wide_taller(-1.0f) == 1.0f && oot_wide_taller(NAN) == 1.0f &&
          oot_wide_taller(game) == 1.0f && oot_wide_taller(2.4f) == 1.0f, "16:9, wider, none: 1");
    CHECK(near_rel(oot_wide_taller(1.6f), 10.0 / 9.0, 1e-6) && near_rel(oot_wide_taller(4.0f / 3.0f), 4.0 / 3.0, 1e-6), "16:10, 4:3");
    CHECK(oot_wide_camera_16_9(game) && oot_wide_camera_16_9(1.78f) && !oot_wide_camera_16_9(1.6f) && !oot_wide_camera_16_9(NAN),
          "a 16:9 camera within 0.01");
    for (unsigned i = 0; i < sizeof angles / sizeof *angles; i++)
        for (unsigned w = 0; w < sizeof wider / sizeof *wider; w++)
            CHECK(bits(oot_wide_lens_angle(angles[i], game, wider[w])) == bits(angles[i]), "bit for bit at %g", wider[w]);

    if (!fails) printf("PASS: 16:9 and wider keep the game's angle; 16:10, 4:3 and 5:4 show the 16:9 view's width and more above and below\n");
    return fails != 0;
}
'''


def check(cond, msg):
    if not cond:
        print("FAIL:", msg)
        sys.exit(1)


def table_help(name):
    """A row's help as the menu shows it: the string literals after its value's text function, joined (tests/test_play_rows.py)"""
    text = (ROOT / "gpu/vk/vk_menu.cpp").read_text(encoding="utf-8")
    body = text[text.index("Row rows[] = {"):text.index("constexpr int kRowsEnd")]
    at = body.index('"%s", &opts.' % name)
    m = re.compile(r'[^"{}]*?,((?:\s*"(?:[^"\\]|\\.)*")+)').match(body, at + len(name) + 2)
    return "".join(re.findall(r'"((?:[^"\\]|\\.)*)"', m.group(1))).replace('\\"', '"') if m else None


def launcher_help(name):
    text = (ROOT / "launcher/Logic/GameOptions/GameOptionsSchema.cs").read_text(encoding="utf-8")
    m = re.search(r'Row\(GameOptionTab\.\w+, "[^"]+", "%s", [^\n]*\n\s*"((?:[^"\\]|\\.)*)"\)' % re.escape(name), text)
    return m.group(1).replace('\\"', '"') if m else None


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default="gcc")
    a = p.parse_args()

    # (the build's hook, put in by nx2/oot_patches.py as the lift has it, and nx2/oot_wide.py's ratio site after the ratio's load)
    ratio = [text for off, word, text in oot_wide.SITES if off == RATIO_SITE and word == 0xbd414260]
    check(len(ratio) == 1, "nx2/oot_wide.py has no ratio site at the camera update's ldr s0, [x19, #0x140] (main+0x4c5334)")
    lifted, n = oot_patches.patch_fov(LIFTED.replace("RATIO_SITE_C", ratio[0]))
    check(n == 1 and lifted.count(oot_patches.FOV_HOOK) == 1, "patch_fov does not put the lens hook in the model")
    hook = lifted.index(oot_patches.FOV_HOOK)
    check(hook < lifted.index("c->x[20]+160ULL") < lifted.index("c->x[20]+172ULL") < lifted.index("c->x[20]+176ULL"),
          "the hook is not before the projection's angle, tangent and ratio are written")
    lifted = lifted.replace('#include "a64.h"\n', "").replace("hos_oot_fov(c, c->x[19]);", "counted_fov(c, c->x[19]);")
    fov = (ROOT / "host/oot_fov.c").read_text(encoding="utf-8")
    check("recomp_store" not in fov, "host/oot_fov.c writes the game's memory (the camera's own angle stays the game's)")
    includes = re.findall(r'^#include "([^"]+)"\n', fov, re.M)
    check("oot_wide_lens.h" in includes and "oot_play.h" in includes, "host/oot_fov.c does not take the rules' headers")
    body = re.sub(r'^#include "[^"]+"\n', "", fov, flags=re.M)
    head = HEAD + "".join('#include "%s"\n' % (ROOT / "host" / name).as_posix() for name in ("oot_play.h", "oot_wide_lens.h"))
    flags = subprocess.CREATE_NO_WINDOW | subprocess.BELOW_NORMAL_PRIORITY_CLASS if os.name == "nt" else 0
    with tempfile.TemporaryDirectory(prefix="oot-wide-lens-") as tmp:
        src, exe = Path(tmp) / "lens.c", Path(tmp) / "lens.exe"
        # (the hook's declaration, which patch_fov writes at the top, before the model's helpers that call it)
        src.write_text(head + body + lifted.replace(oot_patches.FOV_DECL, "") + MAIN, encoding="utf-8")
        for command in ([a.cc, "-std=c11", "-O1", "-Wall", "-Wextra", "-Wno-unused-function", "-Wno-unused-label", str(src), "-o", str(exe), "-lm"],
                        [str(exe)]):
            r = subprocess.run(command, creationflags=flags, capture_output=True, text=True, encoding="utf-8",
                               errors="replace", timeout=60)
            print(r.stdout, end="")
            print(r.stderr, end="", file=sys.stderr)
            if r.returncode:
                raise SystemExit(r.returncode)

    # (the picture's ratio is the host's one global, set before the game runs: host/hos_main.c)
    main_c = (ROOT / "host/hos_main.c").read_text(encoding="utf-8")
    check("volatile float hos_wide_ratio, hos_wide_squeeze, hos_wide_margin;" in main_c and
          "hos_wide_ratio = (float)ow / (float)oh;" in main_c, "host/hos_main.c no longer sets hos_wide_ratio as oot_fov.c reads it")
    # (the help: the menu's two rows say it, the launcher's copy is the menu's, and the 16:10 and 4:3 lines no longer say less)
    # ((12-06) the help's words since the options' rework)
    for name, words in (("Aspect ratio", "narrower ones more above and below"), ("Field of view", "the same on any screen shape")):
        menu = table_help(name)
        check(menu and words in menu, "the menu's %s help does not say %r" % (name, words))
        check(launcher_help(name) == menu, "the launcher's %s help is not the menu's (D:/src/lab sync_schema_help.py)" % name)
    cpp = (ROOT / "gpu/vk/vk_menu.cpp").read_text(encoding="utf-8")
    hints = cpp[cpp.index("MENU_HINTS(hn_ultrawide"):cpp.index("const char* hn_shape(")]
    check("narrower at the sides" not in hints and hints.count("more above") == 2,
          "the Aspect ratio row's 16:10 and 4:3 lines still say the world is narrower at the sides")
    print("PASS: the lens opened for a narrower picture, the game's own at 16:9 and wider, the help and its launcher copy")


if __name__ == "__main__":
    main()
