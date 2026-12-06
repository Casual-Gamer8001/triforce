"""AMD FSR 3.1 frame generation lays the HUD over its made frames by how see-through it is: no halo of the real
frame's background around the HUD.

The HUD's glows, shadows, faint icons and the minimap let the scene through: the picture as presented is D = B + T * S, the
HUD's colour B over the scene S by its see-through amount T. FSR 3.1's HUD-less mode laid the presented pixel over each made
frame whole wherever the HUD is, so the real frame's scene came with it, a halo around every HUD element against the made
frame's moved scene. Now shaders/fg_hud_layer.comp learns T from frame to frame (hud_fit: the HUD stays where it is while
the scene behind it moves, D1 - D0 = T * (S1 - S0)), and shaders/fg_hud_composite.comp lays B + T * the made frame's own
scene (hud_over); where T is unknown (the HUD just appeared or changed, no movement behind it yet), the presented pixel as
before. Both functions, compiled as C++, are run over pictures of a HUD pixel through frames:
  - a see-through HUD over a moving scene: T and B learned; the made pixel is the HUD over the made frame's scene, where the
    presented pixel (the old way) is off by the halo;
  - an opaque HUD, an additive glow: T 0 and 1, the made pixel as the truth;
  - the picture's precision (B10G11R11's 6- and 5-bit mantissas): no false "the HUD changed";
  - the HUD changing (a count, the hearts beating): unknown at once, the presented pixel;
  - a HUD that just appeared, no frame before, nothing moving behind it yet: unknown;
  - the camera still: what was learned is kept;
  - no HUD: the made frame untouched; the native HDR picture (pq): the HUD over it as it is;
  - a slow pan (changes behind the HUD near the picture's rounding) and then a turn: no T from the rounding;
  - a scene brighter than the frame's 1 behind the HUD: the presented pixel (the frame clamps it, the made frame too);
  - a fit that is not one (the image's memory before it was written, NaN, a w outside [0, 2]): started again;
  - the remembered T: a known fit the HUD stops explaining (the menu over it, a fade) starts again but keeps its T in w
    (1 + T; 0: none); where the remembered T explains a frame (the frame before's pair is there), even a still
    scene's, the pixel is known again at once, with the layer's T and B right (a wrong T is caught by explains() on the first
    frame with motion, before its layer is set); with a HUD the old T does not explain (it changed for real), no restore: it learns as a fresh pixel, and when known and reset again it remembers its new T;
  - a pause (the menu, a loading zone, a cutscene) while frame generation stays on by the row: the fit is kept (the shader's
    prev 0 reads it and does not touch it, and sets the layer from the kept T on the first frame after the pause, unless the
    scene or the HUD is over 1 there; an unknown kept fit stays unknown), against a
    new fit image (prev -1: started from nothing, several frames before T is known). vk_framegen.cpp hud_release(keep_fit)
    keeps the fit image and the crop's size for the first, retires them for the second, and hud_layer says which.
And the headers: fg_hud_layer_comp_spv.h and fg_hud_composite_comp_spv.h name the hash of the shader each was made from
(first line), and with glslangValidator are its output byte for byte but glslang's version line. --write makes them.

python -I -B tests/test_fsr3fi_hud_layer.py [--cxx g++] [--glslang glslangValidator] [--write]
"""
import argparse
import hashlib
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import block   # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--glslang", "{glslang}"]

ROOT = Path(__file__).resolve().parents[1]
SHADERS = ROOT / "gpu" / "vk" / "shaders"
PAIRS = [(SHADERS / "fg_hud_layer.comp", SHADERS / "fg_hud_layer_comp_spv.h", "FG_HUD_LAYER_COMP_SPV"),
         (SHADERS / "fg_hud_composite.comp", SHADERS / "fg_hud_composite_comp_spv.h", "FG_HUD_COMPOSITE_COMP_SPV"),
         # ((Triforce) 12-02) the NGX frames' HUD overlay
         (SHADERS / "ngx_fg_ui.comp", SHADERS / "ngx_fg_ui_comp_spv.h", "NGX_FG_UI_COMP_SPV")]


def source_line(comp, var):
    """the header's first line: the shader's hash (line ends as LF, as the checkout has them) and how the header is made"""
    digest = hashlib.sha256(comp.read_bytes().replace(b"\r\n", b"\n")).hexdigest()
    return ("// %s sha256 %s (tests/test_fsr3fi_hud_layer.py --write: glslangValidator -V --target-env vulkan1.3 --vn %s)\n"
            % (comp.name, digest, var)).encode()


def compile_header(glslang, comp, var, out):
    r = subprocess.run([glslang, "-V", "--target-env", "vulkan1.3", "--vn", var, "-o", str(out), str(comp)],
                       capture_output=True, text=True)
    if r.returncode:
        raise SystemExit("%s does not compile:\n%s%s" % (comp.name, r.stdout, r.stderr))
    return out.read_bytes()


def without_version(header):
    """glslang's output without its first line (its own version: two glslang builds differ there alone)"""
    return header.partition(b"\n")[2]


# (just enough of GLSL for hud_fit and hud_over)
SHIM = r'''
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
struct vec3 {
    float r, g, b;
    vec3() : r(0), g(0), b(0) {}
    explicit vec3(float v) : r(v), g(v), b(v) {}
    vec3(float x, float y, float z) : r(x), g(y), b(z) {}
};
struct vec4 {
    float x, y, z, w;
    vec4() : x(0), y(0), z(0), w(0) {}
    explicit vec4(float v) : x(v), y(v), z(v), w(v) {}
    vec4(float a, float b, float c, float d) : x(a), y(b), z(c), w(d) {}
    vec4(vec3 v, float d) : x(v.r), y(v.g), z(v.b), w(d) {}
    vec3 rgb() const { return {x, y, z}; }
};
struct bvec3 { bool r, g, b; };
static vec3 operator+(vec3 a, vec3 b) { return {a.r + b.r, a.g + b.g, a.b + b.b}; }
static vec3 operator-(vec3 a, vec3 b) { return {a.r - b.r, a.g - b.g, a.b - b.b}; }
static vec3 operator*(float s, vec3 a) { return {s * a.r, s * a.g, s * a.b}; }
static vec3 operator+(vec3 a, float s) { return {a.r + s, a.g + s, a.b + s}; }
static bool operator==(vec3 a, vec3 b) { return a.r == b.r && a.g == b.g && a.b == b.b; }
static bool operator==(vec4 a, vec4 b) { return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w; }
static float dot(vec3 a, vec3 b) { return a.r * b.r + a.g * b.g + a.b * b.b; }
static vec3 abs(vec3 a) { return {std::fabs(a.r), std::fabs(a.g), std::fabs(a.b)}; }
using std::abs;   // (GLSL's abs of a float, not the C library's of an int)
static float clamp(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static vec3 clamp(vec3 v, float lo, float hi) { return {clamp(v.r, lo, hi), clamp(v.g, lo, hi), clamp(v.b, lo, hi)}; }
static float min(float a, float b) { return a < b ? a : b; }
static float max(float a, float b) { return a > b ? a : b; }
static bvec3 lessThanEqual(vec3 a, vec3 b) { return {a.r <= b.r, a.g <= b.g, a.b <= b.b}; }
static bool all(bvec3 v) { return v.r && v.g && v.b; }
static bool any(bvec3 v) { return v.r || v.g || v.b; }
static bvec3 greaterThan(vec3 a, vec3 b) { return {a.r > b.r, a.g > b.g, a.b > b.b}; }
static vec3 max(vec3 a, vec3 b) { return {a.r > b.r ? a.r : b.r, a.g > b.g ? a.g : b.g, a.b > b.b ? a.b : b.b}; }
using std::pow;
'''

FIXTURE = r'''
static int bad = 0;
static void need(bool ok, const char* what, double a, double b) {
    if (!ok) bad++, std::printf("FAIL: %s (%.6g against %.6g)\n", what, a, b);
}
// (a value as the B10G11R11 picture keeps it: its mantissa's bits, 6 for red and green, 5 for blue)
static float packed(float v, int bits) {
    if (v <= 0) return 0;
    int e;
    const float m = std::frexp(v, &e);
    return std::ldexp(std::round(m * (1 << (bits + 1))) / (1 << (bits + 1)), e);
}
static vec3 picture(vec3 v) { return {packed(v.r, 6), packed(v.g, 6), packed(v.b, 5)}; }
static float byte(float v) { return std::round(clamp(v, 0, 1) * 255.0f) / 255.0f; }
static vec3 frame(vec3 linear_value) { vec3 e = srgb(linear_value); return {byte(e.r), byte(e.g), byte(e.b)}; }
static float far(vec3 a, vec3 b) { return std::fmax(std::fabs(a.r - b.r), std::fmax(std::fabs(a.g - b.g), std::fabs(a.b - b.b))); }

// The scene behind the pixel at frame i, moving (a camera turn: a different texel each frame)
static vec3 scene_at(int i) {
    return {0.15f + 0.6f * (0.5f + 0.5f * std::sin(i * 1.3f)), 0.2f + 0.5f * (0.5f + 0.5f * std::sin(i * 0.7f + 1.0f)),
            0.3f + 0.4f * (0.5f + 0.5f * std::cos(i * 1.1f))};
}

struct Run {
    vec4 fit, layer;
    bool have = false;
    vec3 s0, d0;
    // (one frame: the picture before the HUD and as presented, as the game blends B over S by T)
    void frame_(vec3 s, vec3 b, float t, bool hud = true) {
        const vec3 s1 = picture(s), d1 = hud ? picture(b + t * s) : s1;
        fit = hud_fit(s1, d1, s0, d0, have, have ? fit : vec4(0.0f), layer);
        s0 = s1, d0 = d1, have = true;
    }
};

// One pixel of fg_hud_layer.comp's main for a HUD pixel, as it reads and writes the fit image: pc_prev -1 the fit image is new
// (its memory as made: started again), 0 no frame before and the fit kept (a pause), 1 the frame before's pictures are bound
static void shader_pixel(int pc_prev, vec4& mem, vec3 s1, vec3 d1, vec3 s0, vec3 d0, vec4& layer) {
    const bool prev = pc_prev > 0;
    mem = hud_fit(s1, d1, s0, d0, prev, pc_prev < 0 ? vec4(0.0f) : mem, layer);
}

// What the made frame shows at a HUD pixel: its own scene m (the made frame's, moved) with this frame's HUD over it
static vec3 made_pixel(const Run& r, vec3 m, vec3 shown) { return hud_over(frame(m), shown, r.layer, false); }

int main() {
    // A see-through HUD (the hearts' glow, the item box's shadow): B over S by T, the scene moving behind it
    const vec3 glow(0.30f, 0.28f, 0.22f);
    const float glow_t = 0.55f;
    Run r;
    for (int i = 0; i < 6; i++) r.frame_(scene_at(i), glow, glow_t);
    need(r.layer.w >= 0, "a see-through HUD over a moving scene: T known after a few frames", r.layer.w, glow_t);
    need(std::fabs(r.layer.w - glow_t) < 0.03f, "T as the game blended it", r.layer.w, glow_t);
    need(far(r.layer.rgb(), glow) < 0.03f, "B, the HUD's own colour", r.layer.x, glow.r);
    // The made frame between this frame and the last: its scene is neither's (the camera between them)
    const vec3 m(0.05f, 0.65f, 0.12f), s_now = scene_at(5);
    const vec3 truth = frame(glow + glow_t * m), shown = frame(glow + glow_t * s_now);
    const vec3 got = made_pixel(r, m, shown);
    need(far(got, truth) <= 3.0f / 255.0f, "the made pixel: the HUD over the made frame's own scene", far(got, truth), 0);
    // (the old way, the presented pixel whole: the real frame's scene through the HUD, the halo)
    need(far(shown, truth) > 40.0f / 255.0f, "(the fixture's halo is there to see: the presented pixel is off)",
         far(shown, truth), 0);

    // An opaque HUD (an icon's body): T 0, the made pixel the HUD's
    Run o;
    const vec3 icon(0.8f, 0.4f, 0.1f);
    for (int i = 0; i < 6; i++) o.frame_(scene_at(i), icon, 0.0f);
    need(o.layer.w >= 0 && o.layer.w < 0.02f, "an opaque HUD: T 0", o.layer.w, 0);
    need(far(made_pixel(o, m, frame(icon)), frame(icon)) <= 2.0f / 255.0f, "an opaque HUD: its own colour", 0, 0);
    // An additive glow (the fairy's): T 1
    Run a;
    for (int i = 0; i < 6; i++) a.frame_(scene_at(i), vec3(0.1f, 0.1f, 0.15f), 1.0f);
    need(a.layer.w > 0.97f, "an additive glow: T 1", a.layer.w, 1);
    need(far(made_pixel(a, m, shown), frame(vec3(0.1f, 0.1f, 0.15f) + m)) <= 3.0f / 255.0f, "an additive glow over the made "
         "frame's scene", 0, 0);

    // Through many frames at the picture's precision: never a false "the HUD changed". (Now and then the faint HUD over a
    // scene comes out as the scene's own value in the picture: no HUD that frame, and the next frame has no pair to check;
    // what was learned is kept through it)
    Run p;
    int unknown = 0, restarts = 0;
    for (int i = 0; i < 400; i++) {
        const float before = p.fit.z;
        p.frame_(scene_at(i), glow, glow_t);
        if (i >= 3 && p.layer.w < 0) unknown++;
        if (i >= 3 && p.fit.z < before) restarts++;
    }
    need(restarts == 0, "400 frames of a still HUD at B10G11R11's precision: never started again", restarts, 0);
    need(unknown <= 4, "and unknown only where the picture cannot tell it from the scene (a frame or two)", unknown, 4);

    // The HUD changes (a count goes up, the hearts beat): unknown at once, the presented pixel
    p.frame_(scene_at(400), vec3(0.9f, 0.1f, 0.1f), 0.2f);
    need(p.layer.w < 0, "the HUD changed: unknown", p.layer.w, -1);
    need(far(hud_over(frame(m), shown, p.layer, false), shown) == 0, "unknown: the presented pixel, as before", 0, 0);
    for (int i = 401; i < 406; i++) p.frame_(scene_at(i), vec3(0.9f, 0.1f, 0.1f), 0.2f);
    need(std::fabs(p.layer.w - 0.2f) < 0.03f, "and learned again", p.layer.w, 0.2);

    // A HUD that just appeared (no HUD there the frame before), or no frame before: unknown
    Run n;
    n.frame_(scene_at(0), glow, glow_t, false);
    n.frame_(scene_at(1), glow, glow_t);
    need(n.layer.w < 0, "a HUD that just appeared: unknown", n.layer.w, -1);
    Run first;
    first.frame_(scene_at(0), glow, glow_t);
    need(first.layer.w < 0, "the first frame: unknown", first.layer.w, -1);
    // Nothing moving behind it yet: unknown
    Run still;
    for (int i = 0; i < 20; i++) still.frame_(scene_at(0), glow, glow_t);
    need(still.layer.w < 0, "a scene that never moved: unknown", still.layer.w, -1);
    // The camera stops: what was learned is kept, however long
    for (int i = 0; i < 300; i++) r.frame_(scene_at(5), glow, glow_t);
    need(std::fabs(r.layer.w - glow_t) < 0.03f, "the camera still: T kept", r.layer.w, glow_t);

    // A calm background after a turn (a plain cliff face, standing by a moving waterline): the scene behind the HUD changes
    // a little every frame, far less than kMinChange. What the turn taught is kept: T stays known (the HUD did not change),
    // and the next turn finds it right, not started again
    Run calm;
    for (int i = 0; i < 6; i++) calm.frame_(scene_at(i), glow, glow_t);
    int calm_unknown = 0, calm_wrong = 0;
    for (int i = 0; i < 300; i++) {
        const float k = 0.004f * (i % 3);
        calm.frame_(vec3(0.20f + k, 0.30f + k, 0.25f - k), glow, glow_t);
        if (calm.layer.w < 0) calm_unknown++;
        else if (std::fabs(calm.layer.w - glow_t) > 0.04f) calm_wrong++;
    }
    need(calm_unknown <= 4, "a calm background after a turn: T stays known", calm_unknown, 4);
    need(calm_wrong == 0, "and stays the HUD's", calm_wrong, 0);
    const float calm_frames = calm.fit.z;
    calm.frame_(scene_at(7), glow, glow_t);
    need(calm.fit.z > calm_frames && calm.layer.w >= 0, "the next turn: known at once, not started again", calm.layer.w, glow_t);

    // No HUD: no layer to lay (the made frame untouched: fg_hud_composite.comp returns at (0, 0, 0, 1))
    Run none;
    for (int i = 0; i < 4; i++) none.frame_(scene_at(i), glow, 0.0f, false);
    need(none.layer == vec4(0.0f, 0.0f, 0.0f, 1.0f) && none.fit == vec4(0.0f), "no HUD: nothing laid, nothing kept", 0, 0);

    // A slow pan: the scene behind the HUD moves by about the picture's rounding a frame, for a long while, then the camera
    // turns. Whenever T is used, it is the HUD's to within the turn's needs (the rounding is not taken for T)
    Run slow;
    int wrong = 0;
    for (int i = 0; i < 120; i++) {
        const float k = 0.0015f * i;
        slow.frame_(vec3(0.30f + k, 0.32f + k * 0.5f, 0.35f - k * 0.3f), glow, glow_t);
        if (slow.layer.w >= 0 && std::fabs(slow.layer.w - glow_t) > 0.04f) wrong++;
    }
    for (int i = 0; i < 6; i++) {
        slow.frame_(scene_at(i), glow, glow_t);
        if (slow.layer.w >= 0 && std::fabs(slow.layer.w - glow_t) > 0.04f) wrong++;
    }
    need(wrong == 0, "a slow pan, then a turn: T, when used, the HUD's", wrong, 0);
    need(slow.layer.w >= 0, "and known after the turn", slow.layer.w, glow_t);

    // A scene brighter than the frame's 1 behind the HUD (the sky, a bloom): the presented pixel, the made frame's scene
    // being clamped at 1 as the frame is
    Run bright;
    for (int i = 0; i < 6; i++) bright.frame_(vec3(1.2f + 0.3f * (i % 2), 0.5f + 0.1f * i, 0.3f), glow, glow_t);
    need(bright.layer.w < 0, "a scene over 1 behind the HUD: the presented pixel", bright.layer.w, -1);

    // A fit that is not one (NaN, the image's memory never written): started again, learned as from nothing
    Run junk;
    junk.frame_(scene_at(0), glow, glow_t);
    junk.fit = vec4(std::nanf(""), std::nanf(""), 7.0f, 0.0f);
    for (int i = 1; i < 6; i++) junk.frame_(scene_at(i), glow, glow_t);
    need(std::fabs(junk.layer.w - glow_t) < 0.03f, "a fit that was NaN: learned again", junk.layer.w, glow_t);

    // A pause (the menu, a loading zone) with frame generation on by the row: the fit image is kept (prev 0), not made again
    // (prev -1). First frame after it: no frame before, T unknown (the presented pixel), the fit read and left as it was.
    // The next: known at once, where a new fit image needs frames to learn from
    Run kept_run;
    for (int i = 0; i < 6; i++) kept_run.frame_(scene_at(i), glow, glow_t);
    need(kept_run.layer.w >= 0 && kept_run.fit.z >= 2.0f, "(the fit before the pause is known)", kept_run.layer.w, glow_t);
    const vec4 before_pause = kept_run.fit;
    vec4 mem_keep = before_pause, mem_new = before_pause, lay_keep, lay_new;
    const vec3 sa = picture(scene_at(10)), da = picture(glow + glow_t * scene_at(10));
    const vec3 sb = picture(scene_at(11)), db = picture(glow + glow_t * scene_at(11));
    shader_pixel(0, mem_keep, sa, da, vec3(), vec3(), lay_keep);
    shader_pixel(-1, mem_new, sa, da, vec3(), vec3(), lay_new);
    need(lay_new.w < 0, "the first frame after a pause, a new fit: T unknown", lay_new.w, -1);
    need(lay_keep.w >= 0 && std::fabs(lay_keep.w - glow_t) < 0.03f, "the first frame after a pause, a kept fit: T known",
         lay_keep.w, glow_t);
    need(mem_keep == before_pause, "prev 0: the fit kept as it was", mem_keep.z, before_pause.z);
    need(mem_new == vec4(0.0f), "prev -1: the fit started again", mem_new.z, 0);
    shader_pixel(1, mem_keep, sb, db, sa, da, lay_keep);
    shader_pixel(1, mem_new, sb, db, sa, da, lay_new);
    need(lay_keep.w >= 0 && std::fabs(lay_keep.w - glow_t) < 0.03f, "the next frame after a kept fit: T known at once",
         lay_keep.w, glow_t);
    need(lay_new.w < 0, "the next frame after a new fit: still unknown", lay_new.w, -1);
    // (a HUD that changed in the pause fails explains() on that next frame: unknown, started again, then learned)
    vec4 mem_chg = before_pause, lay_chg;
    shader_pixel(0, mem_chg, sa, da, vec3(), vec3(), lay_chg);
    shader_pixel(1, mem_chg, sb, picture(vec3(0.9f, 0.1f, 0.1f) + 0.2f * scene_at(11)), sa, da, lay_chg);
    need(lay_chg.w < 0 && mem_chg.rgb() == vec3(0.0f), "a HUD changed in the pause: unknown, the fit started again (T kept)",
         lay_chg.w, -1);

    // The remembered T: a known fit the HUD stops explaining (the menu over it, the HUD fading back in, a screen fade) starts
    // again, but keeps its T in w (1 + T; 0: none). When the old T explains a frame, the
    // fit is known again at once
    Run mem;
    for (int i = 0; i < 6; i++) mem.frame_(scene_at(i), glow, glow_t);
    const float t_known = see_through(mem.fit);
    mem.frame_(scene_at(6), vec3(0.9f, 0.1f, 0.1f), 0.2f);   // (the menu over the HUD: not what T explains)
    need(mem.layer.w < 0, "the HUD changed: unknown", mem.layer.w, -1);
    need(mem.fit.rgb() == vec3(0.0f) && std::fabs(mem.fit.w - (1.0f + t_known)) < 1e-6f,
         "a reset fit remembers T (w = 1 + T)", mem.fit.w, 1.0f + t_known);
    mem.frame_(scene_at(7), glow, glow_t);   // (the HUD back, the pair spans the change: no restore)
    need(mem.layer.w < 0, "the pair spanning the change: not restored, unknown", mem.layer.w, -1);
    mem.frame_(scene_at(8), glow, glow_t);   // (the HUD as it was for two frames: the remembered T explains)
    need(mem.layer.w >= 0 && std::fabs(mem.layer.w - glow_t) < 0.03f, "the HUD back as it was: known again at once",
         mem.layer.w, glow_t);
    need(far(mem.layer.rgb(), glow) < 0.03f, "and B right", mem.layer.x, glow.r);
    need(std::fabs(mem.fit.w - (1.0f + t_known)) < 1e-6f, "and the memory kept", mem.fit.w, 1.0f + t_known);
    // (the same pixel, directly: an unknown fit with T remembered, two frames of the same HUD over a moving scene)
    {
        const vec3 sa2 = picture(scene_at(1)), da2 = picture(glow + glow_t * scene_at(1));
        const vec3 sb2 = picture(scene_at(2)), db2 = picture(glow + glow_t * scene_at(2));
        vec4 m = vec4(0.0f, 0.0f, 0.0f, 1.0f + glow_t), lay;
        shader_pixel(1, m, sb2, db2, sa2, da2, lay);
        need(lay.w >= 0 && std::fabs(lay.w - glow_t) < 0.03f && far(lay.rgb(), glow) < 0.03f,
             "a remembered T the change explains: known at once, T and B", lay.w, glow_t);
        need(m.z >= 2.0f && std::fabs(see_through(m) - glow_t) < 0.03f, "and the fit known", m.z, 2);
        // (little change behind the pixel: any T explains it, so the restore is a guess; a harmless one, since the layer over a
        // still scene's made frame gives about d1 whatever T is, and explains() tests T before it is laid over a moving one)
        vec4 m2 = vec4(0.0f, 0.0f, 0.0f, 1.0f + glow_t), lay2;
        const vec3 sc = vec3(0.30f, 0.30f, 0.30f), sd = sc + vec3(0.01f, 0.01f, 0.01f);
        shader_pixel(1, m2, picture(sd), picture(glow + glow_t * sd), picture(sc), picture(glow + glow_t * sc), lay2);
        need(lay2.w >= 0 && std::fabs(lay2.w - glow_t) < 0.03f && far(lay2.rgb(), glow) < 0.03f && m2.z >= 2.0f &&
             m2.w == 1.0f + glow_t, "little change behind the pixel, the remembered T explains the HUD: restored, known, layer right",
             lay2.w, glow_t);
        // (a still scene after a reset, the HUD unchanged: restored, known)
        vec4 m4 = vec4(0.0f, 0.0f, 0.0f, 1.0f + glow_t), lay4;
        const vec3 still_s = picture(scene_at(3)), still_d = picture(glow + glow_t * scene_at(3));
        shader_pixel(1, m4, still_s, still_d, still_s, still_d, lay4);
        need(lay4.w >= 0 && std::fabs(lay4.w - glow_t) < 0.03f && m4.z >= 2.0f, "a still scene, the HUD unchanged: restored, known",
             lay4.w, glow_t);
        // (a still scene, the HUD changed (brighter): the remembered T does not explain it: not restored, unknown)
        vec4 m5 = vec4(0.0f, 0.0f, 0.0f, 1.0f + glow_t), lay5;
        shader_pixel(1, m5, still_s, picture(1.5f * glow + glow_t * scene_at(3)), still_s, still_d, lay5);
        need(lay5.w < 0 && m5.z < 2.0f, "a still scene, the HUD changed: not restored, unknown", lay5.w, -1);
        // (restored in a still scene with a wrong T (the HUD's real T changed in the pause): the first frame with motion
        // behind the pixel is never laid with it: unknown, the fit started again)
        const float real_t = 0.7f;
        vec4 m6 = vec4(0.0f, 0.0f, 0.0f, 1.0f + glow_t), lay6;
        const vec3 still_d2 = picture(glow + real_t * scene_at(3));
        shader_pixel(1, m6, still_s, still_d2, still_s, still_d2, lay6);
        need(m6.z >= 2.0f, "(restored with the wrong T in the still scene)", m6.z, 2);
        shader_pixel(1, m6, picture(scene_at(5)), picture(glow + real_t * scene_at(5)), still_s, still_d2, lay6);
        need(lay6.w < 0 && m6.rgb() == vec3(0.0f) && m6.z < 2.0f,
             "the wrong T, the first frame with motion: unknown, never laid", lay6.w, -1);
        // (a HUD that really changed: the remembered T does not explain it: no restore, learned as a new pixel)
        vec4 m3 = vec4(0.0f, 0.0f, 0.0f, 1.0f + glow_t), lay3;
        const vec3 other(0.6f, 0.1f, 0.1f);
        shader_pixel(1, m3, sb2, picture(other + 0.2f * scene_at(2)), sa2, picture(other + 0.2f * scene_at(1)), lay3);
        need(lay3.w < 0 && m3.z == 1.0f, "a HUD the remembered T does not explain: no restore", lay3.w, -1);
    }
    // (it learns the new T as a fresh pixel would, and after being known and reset again, remembers the new T)
    vec4 chg = vec4(0.0f, 0.0f, 0.0f, 1.0f + glow_t), chg_layer;
    const vec3 other(0.6f, 0.1f, 0.1f);
    for (int i = 0; i < 8; i++) {
        const vec3 s_i = picture(scene_at(i)), d_i = picture(other + 0.2f * scene_at(i));
        const vec3 s_p = picture(scene_at(i - 1)), d_p = picture(other + 0.2f * scene_at(i - 1));
        shader_pixel(i ? 1 : 0, chg, s_i, d_i, s_p, d_p, chg_layer);
    }
    need(chg_layer.w >= 0 && std::fabs(chg_layer.w - 0.2f) < 0.03f, "the new T learned as a fresh pixel's", chg_layer.w, 0.2);
    need(std::fabs(chg.w - (1.0f + glow_t)) < 1e-6f, "(the old memory kept while it learns)", chg.w, 1.0f + glow_t);
    shader_pixel(1, chg, picture(scene_at(8)), picture(glow + glow_t * scene_at(8)), picture(scene_at(7)),
                 picture(other + 0.2f * scene_at(7)), chg_layer);
    need(chg_layer.w < 0 && chg.rgb() == vec3(0.0f) && std::fabs(chg.w - 1.2f) < 0.03f,
         "known, then reset again: the new T remembered", chg.w, 1.2);

    // A fit that is not one in w: out of [0, 2], NaN: started again (a kept fit, prev 0, shows it at once)
    for (float w : {2.5f, -0.5f, std::nanf("")}) {
        vec4 mw = vec4(0.11f, 0.2f, 5.0f, w), layw;
        shader_pixel(0, mw, picture(scene_at(3)), picture(glow + glow_t * scene_at(3)), vec3(), vec3(), layw);
        need(mw == vec4(0.0f) && layw.w < 0, "a fit whose w is out of range or NaN: started again", mw.w, 0);
    }
    {   // (w in range is accepted)
        vec4 mw = vec4(0.11f, 0.2f, 5.0f, 2.0f), layw;
        shader_pixel(0, mw, picture(scene_at(3)), picture(glow + glow_t * scene_at(3)), vec3(), vec3(), layw);
        need(mw == vec4(0.11f, 0.2f, 5.0f, 2.0f), "a fit whose w is in range: kept", mw.w, 2);
    }

    // A kept fit on the first frame after a pause (prev 0): the layer is set from the kept T; a scene over 1 behind the
    // pixel, or an unknown kept fit: unknown
    {
        Run k;
        for (int i = 0; i < 6; i++) k.frame_(scene_at(i), glow, glow_t);
        vec4 mk = k.fit, lay;
        const vec3 sk = picture(scene_at(12));
        shader_pixel(0, mk, sk, picture(glow + glow_t * scene_at(12)), vec3(), vec3(), lay);
        need(lay.w >= 0 && std::fabs(lay.w - glow_t) < 0.03f && far(lay.rgb(), glow) < 0.03f,
             "a kept fit, the first frame after a pause: the layer from the kept T", lay.w, glow_t);
        need(mk == k.fit, "(the fit returned unchanged)", mk.z, k.fit.z);
        vec4 mb = k.fit;
        shader_pixel(0, mb, picture(vec3(1.3f, 0.5f, 0.4f)), picture(glow + glow_t * vec3(1.3f, 0.5f, 0.4f)), vec3(), vec3(),
                     lay);
        need(lay.w < 0, "a scene over 1 behind it, the first frame after a pause: unknown", lay.w, -1);
        vec4 mu = vec4(0.0f, 0.0f, 1.0f, 0.0f);
        shader_pixel(0, mu, sk, picture(glow + glow_t * scene_at(12)), vec3(), vec3(), lay);
        need(lay.w < 0, "an unknown kept fit, the first frame after a pause: unknown", lay.w, -1);
    }

    // The native HDR picture (pq): encoded already, the HUD over it as it is
    const vec4 l(0.2f, 0.1f, 0.0f, 0.5f);
    const vec3 hdr = hud_over(vec3(0.6f, 0.4f, 0.2f), vec3(0, 0, 0), l, true);
    need(far(hdr, vec3(0.5f, 0.3f, 0.1f)) < 1e-6f, "native HDR: B + T * the made pixel as it is", hdr.r, 0.5);
    // (the sRGB pair round-trips)
    for (float v : {0.0f, 0.002f, 0.04045f, 0.2f, 0.5f, 0.9f, 1.0f})
        need(std::fabs(srgb1(linear1(v)) - v) < 1e-5f, "sRGB decode and encode undo each other", srgb1(linear1(v)), v);
    if (bad) return 1;
    std::printf("hud layer: T and B learned from the frames, the HUD over the made frame's own scene, unknown -> presented\n");
    return 0;
}
'''


def cut(text, sig):
    """a function cut from a shader, as C++: out parameters by reference, .rgb and .a of a vec4 as the shim has them"""
    return "\nstatic " + block(text, sig).replace("out vec4 ", "vec4& ").replace(".rgb", ".rgb()").replace("l.a", "l.w")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    p.add_argument("--glslang", default="glslangValidator")
    p.add_argument("--write", action="store_true", help="make the two headers from their shaders")
    a = p.parse_args()
    glslang = shutil.which(a.glslang)
    if a.write:
        if not glslang:
            raise SystemExit("--write needs %s" % a.glslang)
        with tempfile.TemporaryDirectory(prefix="fg-hud-layer-") as tmp:
            for comp, header, var in PAIRS:
                header.write_bytes(source_line(comp, var) + compile_header(glslang, comp, var, Path(tmp) / "out.h"))
                print("wrote %s" % header)
        return
    for comp, header, var in PAIRS:
        if not comp.exists() or not header.exists():
            raise SystemExit("%s or its header is missing: the HUD is laid over the made frames whole, halo and all"
                             % comp.name)
        first = header.read_bytes().partition(b"\n")[0]
        if first + b"\n" != source_line(comp, var):
            raise SystemExit("%s was not made from this %s (its first line names another hash or command): "
                             "python -I -B tests/test_fsr3fi_hud_layer.py --write" % (header.name, comp.name))
    layer = PAIRS[0][0].read_text(encoding="utf-8")
    over = PAIRS[1][0].read_text(encoding="utf-8")
    main = block(layer, "void main()")
    # (shader_pixel in the fixture is these lines: prev 1 the frame before's pictures are bound, -1 a new fit image)
    if "const bool prev = pc.prev > 0;" not in main or \
            "hud_fit(s1, d1, s0, d0, prev, pc.prev < 0 ? vec4(0.0) : imageLoad(fit, g), l);" not in main:
        raise SystemExit("fg_hud_layer.comp: main does not run hud_fit on the two frames' pictures, the fit read unless "
                         "the fit image is new (prev -1)")
    # (main's shortcut for the pixels with no HUD, where hud_fit is not run: with a new fit image their fit starts too, or
    # a pixel the HUD reaches later reads the image's memory as it was made. No frame before alone (a pause) keeps it)
    if "if (pc.prev < 0) imageStore(fit, g, vec4(0.0));" not in main:
        raise SystemExit("fg_hud_layer.comp: main leaves the fit of a pixel with no HUD as it was when the fit image is "
                         "new")
    # (the host: vk_framegen.cpp. A pause keeps the fit image and its crop's size; a release for good retires both; the
    # layer's pass says -1 for a new fit image, 0 for no frame before, 1 for a frame before)
    fg_src = (ROOT / "gpu" / "vk" / "vk_framegen.cpp").read_text(encoding="utf-8")
    rel = block(fg_src, "void hud_release(bool keep_fit)")
    if "if (!keep_fit) hud_retire(hud.fit), hud.sw = hud.sh = 0;" not in rel:
        raise SystemExit("vk_framegen.cpp: hud_release does not keep the fit and its crop's size when told to, and "
                         "retire them when not")
    if "hud_retire(hud.fit)" in rel.replace("if (!keep_fit) hud_retire(hud.fit)", "") or "hud.sw" in rel.replace(
            "hud.sw = hud.sh = 0;", ""):
        raise SystemExit("vk_framegen.cpp: hud_release lets go of the fit or its size where keep_fit does not decide it")
    # ((Triforce, 12-05) framegen_idle releases FSR 3.1 and, unless NVIDIA DLSS frame generation is taking the picture
    # without the HUD (its images kept then), the HUD's images: either way the fit is kept while frame generation is on)
    idle = block(fg_src, "void framegen_idle(bool recorded)")
    if "fsr3fi::release();" not in idle or "if (!dlssg_takes_hud()) hud_release(on);" not in idle:
        raise SystemExit("vk_framegen.cpp: framegen_idle does not keep the HUD's fit while frame generation is on")
    lay = block(fg_src, "bool hud_layer(VkCommandBuffer cmd")
    if "const bool new_fit = !hud.fit.image;" not in lay or "new_fit ? -1 : hud.prev ? 1 : 0" not in lay or \
            lay.index("const bool new_fit") > lay.index("hud_image(cmd, hud.fit"):
        raise SystemExit("vk_framegen.cpp: hud_layer does not tell a new fit image (-1) from a kept one before it makes it")
    if "hud_over(m, texelFetch(shown, g, 0).rgb, l, pc.pq != 0)" not in block(over, "void main()"):
        raise SystemExit("fg_hud_composite.comp: main does not lay the HUD with hud_over")
    fixture = SHIM + "".join(cut(layer, f) for f in ("float see_through(", "bool known(", "bool explains(",
                                                      "vec4 hud_fit(")) \
        + "".join(cut(over, f) for f in ("float srgb1(", "vec3 srgb(", "float linear1(", "vec3 linear(", "vec3 hud_over(")) \
        + FIXTURE
    consts = "".join(line + "\n" for line in layer.splitlines() if line.startswith("const float k"))
    fixture = fixture.replace("using std::pow;\n", "using std::pow;\n" + "static " + consts.replace("\nconst", "\nstatic const"))
    with tempfile.TemporaryDirectory(prefix="fg-hud-layer-") as tmp:
        cpp, exe = Path(tmp) / "fixture.cpp", Path(tmp) / "fixture.exe"
        cpp.write_text(fixture, encoding="utf-8")
        subprocess.run([a.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", str(cpp), "-o",
                        str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
        for comp, header, var in PAIRS:
            if glslang:
                made = compile_header(glslang, comp, var, Path(tmp) / "out.h")
                if without_version(made) != without_version(header.read_bytes().partition(b"\n")[2]):
                    raise SystemExit("%s is not glslang's output for %s: python -I -B tests/test_fsr3fi_hud_layer.py --write"
                                     % (header.name, comp.name))
                print("%s: glslang's output for this %s" % (header.name, comp.name))
            else:
                print("%s: names this %s (no %s here to compile it)" % (header.name, comp.name, a.glslang))


if __name__ == "__main__":
    main()
