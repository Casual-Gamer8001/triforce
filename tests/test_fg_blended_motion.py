"""Frame generation's own motion for the draws blended over the scene (the hookshot's aiming laser): the decisions, as pure
functions in gpu/vk/vk_fg_blended.h, compiled with a C compiler as they are.

- the mesh fingerprint (FNV-1a 64 of the index count, the index bytes and the vertex bytes) of a small buffer, against a value
  worked out here by another route, and the listed programs: one beam/dot fingerprint (six beam/dot programs) and two arrow programs;
- the selection: each condition on its own flips the answer; a draw whose index count is not listed never asks for a hash;
  a draw whose range cannot be read is not selected;
- the depth rule (in front, within the tolerance, behind, and the fallback without camera planes);
- the split that hands slots to the upscaler's chain leaves the new kind out;
- the wiring (source level): the renderer asks the header, in the order cheap conditions, count, hash, list; vk_temporal.cpp
  splits through the header's function; the shader names the header as its twin;
- the cover (what the laser's own draws left on the picture is kept): the first-draw and keep rules as C functions, the
  threshold a constant, the redraws of both blended batches bound to the pair of copies, the before copy at the first selected
  draw, the after copy at the run's end with the take-time copy as fallback, and the whole-quad fallback logged once;
- the checks bite: a header with a condition or the count check removed fails the C test.

python -I -B tests/test_fg_blended_motion.py [--cc gcc]
"""
import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "gcc"]

ROOT = Path(__file__).resolve().parents[1]


def check(cond, what):
    if not cond:
        raise SystemExit("FAIL: " + what)


def read(path):
    return (ROOT / path).read_text(encoding="utf-8")


def fnv1a(data, h=0xcbf29ce484222325):
    for b in data:
        h = ((h ^ b) * 0x100000001b3) & 0xffffffffffffffff
    return h


# a small mesh: 6 indices (16-bit), 4 vertices of 8 bytes
IDX = bytes([0, 0, 1, 0, 2, 0, 2, 0, 1, 0, 3, 0])
VTX = bytes(range(1, 33))
COUNT = 6
KNOWN = fnv1a(VTX, fnv1a(IDX, fnv1a(COUNT.to_bytes(4, "little"))))

C_TEST = r'''
#include <stdio.h>
#include <string.h>
#include "%(root)s/gpu/vk/vk_fg_blended.h"

#define T(c) do { if (!(c)) { printf("FAIL line %%d: %%s\n", __LINE__, #c); return 1; } } while (0)

static const unsigned char IDX[] = {%(idx)s};
static const unsigned char VTX[] = {%(vtx)s};
static int asked, readable = 1;
static unsigned long long fp_value = 0x%(laser_fp)sull;
static unsigned long long hash_cb(void* ctx) {
    (void)ctx;
    asked++;
    return readable ? fp_value : 0;
}

/* a beam or dot draw with every condition right, and an arrow's */
static struct fgbm_draw beam_draw(void) {
    struct fgbm_draw d;
    memset(&d, 0, sizeof d);
    d.program = 0xbf488787375d179cull, d.list = 1, d.indexed = 1, d.instances = 1, d.count = 12, d.targets = 1, d.blend = 1,
    d.depth_test = 1, d.scene = 1, d.on = 1, d.wanted = 1;
    return d;
}
static struct fgbm_draw arrow_draw(void) {
    struct fgbm_draw d;
    memset(&d, 0, sizeof d);
    d.program = 0x2698668c279a3a12ull, d.strip = 1, d.instances = 4, d.count = 4, d.targets = 1, d.blend = 1, d.scene = 1, d.on = 1,
    d.wanted = 1;
    return d;
}
#define SELECT(d) fgbm_select(&(d), hash_cb, 0)
#define BEAM_FLIP(f, v) do { struct fgbm_draw d = beam_draw(); d.f = (v); T(SELECT(d) == FGBM_NONE); } while (0)
#define ARROW_FLIP(f, v) do { struct fgbm_draw d = arrow_draw(); d.f = (v); T(SELECT(d) == FGBM_NONE); } while (0)

int main(void) {
    /* the fingerprint */
    T(fgbm_fingerprint(%(count)d, IDX, sizeof IDX, VTX, sizeof VTX) == 0x%(known)sull);
    T(fgbm_fingerprint(%(count)d + 1, IDX, sizeof IDX, VTX, sizeof VTX) != 0x%(known)sull);
    T(fgbm_fingerprint(%(count)d, IDX, sizeof IDX, VTX, sizeof VTX - 1) != 0x%(known)sull);
    T(fgbm_fingerprint(0, 0, 0, 0, 0) == fgbm_fingerprint(0, 0, 0, 0, 0));
    /* the constants */
    T(FGBM_BEAM_FINGERPRINT == 0x1adac32acaf33319ull && FGBM_BEAM_INDICES == 12);
    T(FGBM_ARROW_VERTICES == 4 && FGBM_ARROW_INSTANCES == 4);
    {
        static const unsigned long long beams[] = {0xbf488787375d179cull, 0xb9b3442adc782a47ull, 0x1843f6bb3f6cdf37ull,
                                                   0xf5275b95a5d424cfull, 0x7a7c0b679c4d15e2ull, 0xd465d4f187a0cfacull};
        static const unsigned long long arrows[] = {0x2698668c279a3a12ull, 0xe215273bb4af266cull};
        T(FGBM_BEAM_PROGRAMS == 6 && FGBM_ARROW_PROGRAMS == 2);
        for (int i = 0; i < 6; i++) {
            T(fgbm_beam_program(beams[i]) && !fgbm_arrow_program(beams[i]) && !fgbm_per_copy_program(beams[i]));
            asked = 0, readable = 1, fp_value = FGBM_BEAM_FINGERPRINT;
            struct fgbm_draw d = beam_draw();
            d.program = beams[i];
            T(SELECT(d) == FGBM_BEAM && asked == 1);
        }
        for (int i = 0; i < 2; i++) {
            T(fgbm_arrow_program(arrows[i]) && !fgbm_beam_program(arrows[i]) && fgbm_per_copy_program(arrows[i]));
            asked = 0;
            struct fgbm_draw d = arrow_draw();
            d.program = arrows[i];
            T(SELECT(d) == FGBM_ARROW && asked == 0);   /* (an arrow is told by its shape: no hash) */
        }
        T(!fgbm_beam_program(0) && !fgbm_arrow_program(0) && !fgbm_per_copy_program(0));
        T(!fgbm_beam_program(0x00b00daa74d50fb9ull) && !fgbm_per_copy_program(0x31c4f975a5c806e3ull));   /* (the laser's other programs) */
    }
    /* a beam or dot: all pass */
    asked = 0, readable = 1, fp_value = FGBM_BEAM_FINGERPRINT;
    {
        struct fgbm_draw d = beam_draw();
        T(SELECT(d) == FGBM_BEAM && asked == 1);
    }
    /* each draw-type condition flips it alone, and none asks for a hash */
    asked = 0;
    BEAM_FLIP(list, 0);          /* not a triangle list */
    BEAM_FLIP(strip, 1);         /* a strip */
    BEAM_FLIP(indexed, 0);       /* not indexed */
    BEAM_FLIP(mesh, 1);
    BEAM_FLIP(indirect, 1);
    BEAM_FLIP(instances, 2);
    BEAM_FLIP(targets, 0);       /* no scene colour or depth target */
    BEAM_FLIP(blend, 0);
    BEAM_FLIP(depth_test, 0);
    BEAM_FLIP(depth_write, 1);
    BEAM_FLIP(ui_tag, 1);        /* a world-UI draw (UI wins) */
    BEAM_FLIP(second, 1);
    BEAM_FLIP(retarget, 1);      /* recorded for the upscaler's retarget */
    BEAM_FLIP(scene, 0);         /* a scene size or format the chain does not take */
    BEAM_FLIP(on, 0);            /* the switch (or frame generation) off */
    BEAM_FLIP(wanted, 0);        /* motion not wanted */
    BEAM_FLIP(count, 11);        /* another index count */
    BEAM_FLIP(count, 13);
    BEAM_FLIP(count, 0);
    BEAM_FLIP(program, 0x1ull);                  /* a program that is not listed (with the laser's mesh: asked of nothing) */
    BEAM_FLIP(program, 0x2698668c279a3a12ull);   /* an arrow's program with a beam's shape */
    T(asked == 0);
    { struct fgbm_draw d = beam_draw(); d.instances = 0; T(SELECT(d) == FGBM_BEAM); }   /* (no instances counted: one) */
    /* a listed program whose mesh is another: the hash is asked and the draw is not selected */
    asked = 0, fp_value = FGBM_BEAM_FINGERPRINT + 1;
    { struct fgbm_draw d = beam_draw(); T(SELECT(d) == FGBM_NONE && asked == 1); }
    fp_value = 0xa2df1db40f46aaccull;   /* (the old table's fingerprints select nothing now) */
    { struct fgbm_draw d = beam_draw(); T(SELECT(d) == FGBM_NONE); }
    /* a range that cannot be read: not selected */
    fp_value = FGBM_BEAM_FINGERPRINT, readable = 0, asked = 0;
    { struct fgbm_draw d = beam_draw(); T(SELECT(d) == FGBM_NONE && asked == 1); }
    readable = 1;
    /* the arrows: the exact shape, each condition on its own */
    asked = 0;
    {
        struct fgbm_draw d = arrow_draw();
        T(SELECT(d) == FGBM_ARROW);
        d.program = 0xe215273bb4af266cull;
        T(SELECT(d) == FGBM_ARROW);
    }
    ARROW_FLIP(strip, 0);        /* not a strip */
    ARROW_FLIP(list, 1);         /* a list (with the strip still set, a draw that is both) */
    ARROW_FLIP(indexed, 1);
    ARROW_FLIP(mesh, 1);
    ARROW_FLIP(indirect, 1);
    ARROW_FLIP(instances, 1);
    ARROW_FLIP(instances, 3);
    ARROW_FLIP(instances, 5);
    ARROW_FLIP(count, 3);
    ARROW_FLIP(count, 5);
    ARROW_FLIP(targets, 0);
    ARROW_FLIP(blend, 0);
    ARROW_FLIP(depth_test, 1);
    ARROW_FLIP(depth_write, 1);
    ARROW_FLIP(ui_tag, 1);
    ARROW_FLIP(second, 1);
    ARROW_FLIP(retarget, 1);
    ARROW_FLIP(scene, 0);
    ARROW_FLIP(on, 0);
    ARROW_FLIP(wanted, 0);
    ARROW_FLIP(program, 0x1ull);                 /* not listed */
    ARROW_FLIP(program, 0xbf488787375d179cull);  /* a beam's program with an arrow's shape */
    T(asked == 0);
    /* the depth rule: planes n = 1, f = 100, tolerance 10 (thousandths): depth as the game's 0..1 */
    {
        const float n = 1.0f, f = 100.0f;
        const float scene = 0.5f;                                   /* z = n f / (n + (1 - d)(f - n)) = 100 / 50.5 */
        const float zs = n * f / (n + (1.0f - scene) * (f - n));
        /* a depth that gives z = zs * 0.5 (in front), zs * 1.005 (within), zs * 1.05 (behind) */
        #define DEPTH_AT(z) (1.0f - ((n * f / (z)) - n) / (f - n))
        T(fgbm_depth_keep(DEPTH_AT(zs * 0.5f), scene, n, f, 10, 1));
        T(fgbm_depth_keep(DEPTH_AT(zs * 1.005f), scene, n, f, 10, 1));
        T(!fgbm_depth_keep(DEPTH_AT(zs * 1.05f), scene, n, f, 10, 1));
        T(fgbm_depth_keep(scene, scene, n, f, 10, 1));
        T(fgbm_depth_keep(DEPTH_AT(zs * 1.05f), scene, n, f, 100, 1));   /* (a wider tolerance keeps it) */
        /* without planes: depth steps of the float's bits, 64 */
        float ahead = scene, near_ = scene, far_ = scene;
        unsigned u;
        memcpy(&u, &ahead, 4), u -= 1000, memcpy(&ahead, &u, 4);
        memcpy(&u, &near_, 4), u += 60, memcpy(&near_, &u, 4);
        memcpy(&u, &far_, 4), u += 65, memcpy(&far_, &u, 4);
        T(fgbm_depth_keep(ahead, scene, 0, 0, 10, 0));
        T(fgbm_depth_keep(near_, scene, 0, 0, 10, 0));
        T(!fgbm_depth_keep(far_, scene, 0, 0, 10, 0));
        T(!fgbm_depth_keep(far_, scene, 1.0f, 1.0f, 10, 1));   /* (planes that are no perspective: the steps too) */
    }
    /* the tolerance's top two bits are debug flags in the cameras' buffer's word: masked as the shader does */
    {
        const float n = 1.0f, f = 100.0f, scene = 0.5f;
        const float zs = n * f / (n + (1.0f - scene) * (f - n));
        T(!fgbm_depth_keep(DEPTH_AT(zs * 1.05f), scene, n, f, 10u | 0x80000000u, 1));
        T(!fgbm_depth_keep(DEPTH_AT(zs * 1.05f), scene, n, f, 10u | 0x40000000u, 1));
        T(fgbm_depth_keep(DEPTH_AT(zs * 1.005f), scene, n, f, 10u | 0xc0000000u, 1));
    }
    /* the guest runs the fingerprint reads */
    {
        uint64_t off = 7, n = 7;
        T(fgbm_index_run(66, 1, 10, 1, &off, &n) && off == 20 && n == 132);
        T(fgbm_index_run(87, 2, 1, 1, &off, &n) && off == 4 && n == 348);
        T(fgbm_index_run(5, 0, 3, 1, &off, &n) && off == 3 && n == 5);
        T(!fgbm_index_run(66, 3, 0, 1, &off, &n) && !fgbm_index_run(66, -1, 0, 1, &off, &n));   /* another index type */
        T(!fgbm_index_run(66, 1, 0, 0, &off, &n));                                              /* no index buffer */
        T(!fgbm_index_run(0, 1, 0, 1, &off, &n) && !fgbm_index_run(-4, 1, 0, 1, &off, &n));     /* no indices */
        T(fgbm_index_run(16384, 2, 0, 1, &off, &n) && n == 65536);                              /* the cap itself */
        T(!fgbm_index_run(16385, 2, 0, 1, &off, &n) && !fgbm_index_run(65537, 0, 0, 1, &off, &n) && !fgbm_index_run(32769, 1, 0, 1, &off, &n));
        T(fgbm_vertex_run(2, 5, 3, 32, 1, &off, &n) && off == 160 && n == 128);
        T(fgbm_vertex_run(1, 1, -1, 32, 1, &off, &n) && off == 0 && n == 32);                   /* vertex 0 */
        T(!fgbm_vertex_run(1, 4, -2, 32, 1, &off, &n));                                         /* a vertex below 0 */
        T(!fgbm_vertex_run(2, 5, 0, 32, 0, &off, &n));                                          /* no stream 0 */
        T(!fgbm_vertex_run(2, 5, 0, 0, 1, &off, &n));                                           /* no stride */
        T(!fgbm_vertex_run(5, 2, 0, 32, 1, &off, &n));                                          /* no vertices */
        T(fgbm_vertex_run(0, 2047, 0, 32, 1, &off, &n) && n == 65536);                          /* the cap itself */
        T(!fgbm_vertex_run(0, 2048, 0, 32, 1, &off, &n));
        T(fgbm_vertex_run(0xffffffffu, 0xffffffffu, 0, 32, 1, &off, &n) && off == 0xffffffffull * 32ull);   /* (no 32-bit wrap) */
    }
    /* the stored draws' stale rule, over the frames of a scene that draws a blended effect every frame: that frame's kept
       draws stay in the list through the upscale, so the first capture of the next frame finds it not empty */
    {
        struct { uint64_t frame; unsigned long n; } cap = {9, 0};   /* capture_frame, and the list's size */
        unsigned long used = 0;                                     /* the buffer's bytes given out */
        int cleared = 0;
        for (uint64_t f = 10; f < 20; f++) {
            /* a draw recorded before the upscale (the laser's) */
            if (fgbm_capture_stale(f, cap.frame, cap.n)) { cap.n = 0, used = 0, cleared++; }
            if (!cap.n) cap.frame = f;
            cap.n++, used += 100;
            /* more of the scene's, then the upscale takes the list: the blended draw is kept, the buffer moves on */
            cap.n++, used += 100;
            cap.n = 1, used = 0;
            cap.frame = fgbm_capture_frame_after_take(cap.frame, f, 1);
            /* a piece recorded after the upscale (a bubble's): it lands in the new buffer, and must survive the next first capture */
            cap.n++, used += 100;
            T(used == 100);
            T(cap.n == 2);
        }
        T(cleared == 0);
        /* a frame that went by without an upscale: stale, as before */
        T(fgbm_capture_stale(20, 18, 2) == 1);
        T(fgbm_capture_stale(19, 18, 2) == 0);
        T(fgbm_capture_stale(5, 5, 32768) == 1);   /* (a full list always is) */
        /* nothing kept: the frame is not moved on (the list is empty and the next capture sets it) */
        T(fgbm_capture_frame_after_take(12, 14, 0) == 12);
        T(fgbm_capture_frame_after_take(12, 14, 3) == 14);
    }
    /* the capture word: the address in the low 48 bits, the per-copy span above them (an instanced draw's copies) */
    {
        uint64_t w = 0;
        T(fgbm_word_pack(0x7fff12345670ull, 0, &w) == 1 && w == 0x7fff12345670ull);   /* (no span: the address as it always was) */
        T(fgbm_word_pack(0x7fff12345670ull, 24, &w) == 1);
        T(fgbm_word_address(w) == 0x7fff12345670ull && fgbm_word_span(w) == 24 && (w >> 48) == 24);
        T(fgbm_word_pack(0x7fff12345670ull, 0xffffu, &w) == 1 && fgbm_word_span(w) == 0xffffu);
        T(fgbm_word_pack(0x7fff12345670ull, 0x10000u, &w) == 0);   /* (a span that does not fit: no capture) */
        T(fgbm_word_pack(1ull << 48, 4, &w) == 0);   /* (an address that does not fit under the span) */
        T(fgbm_word_pack(0, 4, &w) == 1 && fgbm_word_address(w) == 0);   /* (zero stays zero: nothing stored) */
    }
    /* the slot: a single-instance draw (span 0) stores at exactly VertexIndex - first, below the count, whatever its instance */
    {
        uint32_t slot, v, rel, first, total;
        const uint32_t firsts[] = {0u, 3u, 100u, 0xfffffff0u};   /* (a first near the top wraps as the old subtraction did) */
        for (int f = 0; f < 4; f++)
            for (total = 0; total < 9; total += 4)
                for (v = 0; v < 12; v++)
                    for (rel = 0; rel < 8; rel++) {
                        first = firsts[f];
                        const uint32_t vi = first + v;
                        const uint32_t old_slot = vi - first;
                        const int old_wanted = old_slot < total;   /* (the store as it was: CapturePosition before) */
                        const int got = fgbm_capture_slot(vi, first, 0, rel, total, &slot);
                        T(got == old_wanted);
                        if (got) T(slot == old_slot);
                    }
    }
    /* an instanced draw: span 4, 4 copies, 16 slots from vertex 10: copy r's vertex v is slot v + 4 r */
    {
        uint32_t slot;
        for (uint32_t rel = 0; rel < 4; rel++)
            for (uint32_t v = 0; v < 4; v++) {
                T(fgbm_capture_slot(10 + v, 10, 4, rel, 16, &slot) == 1);
                T(slot == v + 4 * rel);
            }
        T(fgbm_capture_slot(14, 10, 4, 1, 16, &slot) == 0);   /* (past the copy's span: it would be the next copy's slot) */
        T(fgbm_capture_slot(9, 10, 4, 2, 16, &slot) == 0);   /* (before the first vertex: wraps, never a slot) */
        T(fgbm_capture_slot(10, 10, 4, 4, 16, &slot) == 0);   /* (a fifth copy: past the total) */
        T(fgbm_capture_slot(13, 10, 4, 3, 16, &slot) == 1 && slot == 15);
        T(fgbm_capture_slot(10, 10, 4, 3, 15, &slot) == 1 && slot == 12);
        T(fgbm_capture_slot(13, 10, 4, 3, 15, &slot) == 0);   /* (the total bounds the last copy) */
    }
    /* the upscaler's chain keeps the scene's slots only */
    T(fgbm_chain_keeps(0, 0) == 1);
    T(fgbm_chain_keeps(1, 0) == 0);
    T(fgbm_chain_keeps(0, 1) == 0);
    T(fgbm_chain_keeps(1, 1) == 0);
    /* the painted pixels: one copy of the scene a frame, and the rule that keeps a fragment only where the draws changed it */
    T(fgbm_cover_first(~0ull, 5) == 1);
    T(fgbm_cover_first(5, 5) == 0);   /* (a second selected draw of the same frame: no second copy) */
    T(fgbm_cover_first(5, 6) == 1);
    {
        const float b[3] = {0.5f, 0.25f, 0.125f};
        float a[3] = {0.5f, 0.25f, 0.125f};
        T(fgbm_cover_keep(b, a, 4) == 0);   /* (nothing painted) */
        a[1] = 0.25f + 0.003f;
        T(fgbm_cover_keep(b, a, 4) == 0);   /* (within the threshold: 3 thousandths of the range, threshold 4) */
        a[1] = 0.25f + 0.005f;
        T(fgbm_cover_keep(b, a, 4) == 1);   /* (past it, in one channel) */
        a[1] = 0.25f - 0.005f;
        T(fgbm_cover_keep(b, a, 4) == 1);   /* (darker counts as painted too) */
        a[1] = 0.25f, a[2] = 0.125f + 0.01f;
        T(fgbm_cover_keep(b, a, 4) == 1);   /* (any channel) */
        a[2] = 0.125f;
        a[0] = 0.5f + 0.25f;
        T(fgbm_cover_keep(b, a, 250) == 0);   /* (exactly the threshold, 0.25 of the range: not past it) */
        a[0] = 0.5f;
        T(fgbm_cover_keep(b, a, 0) == 1);   /* (threshold 0: every fragment stays) */
    }
    printf("PASS\n");
    return 0;
}
'''


def c_source(root):
    return C_TEST % {
        "root": Path(root).as_posix(),
        "idx": ",".join(str(b) for b in IDX),
        "vtx": ",".join(str(b) for b in VTX),
        "count": COUNT,
        "known": "%016x" % KNOWN,
        "laser_fp": "1adac32acaf33319",
    }


def run_c(cc, root, header_override=None):
    with tempfile.TemporaryDirectory() as tmp:
        t = Path(tmp)
        if header_override is not None:
            (t / "gpu" / "vk").mkdir(parents=True)
            (t / "gpu" / "vk" / "vk_fg_blended.h").write_text(header_override, encoding="utf-8")
            root = t
        src = t / "t.c"
        src.write_text(c_source(root), encoding="utf-8")
        exe = t / "t"
        build = subprocess.run([cc, "-std=gnu11", "-Wall", "-Werror", "-O1", str(src), "-o", str(exe)], text=True, capture_output=True)
        if build.returncode != 0:
            return None, build.stderr
        run = subprocess.run([str(exe)], text=True, capture_output=True, timeout=30)
        return run, run.stdout + run.stderr


def test_logic(cc):
    check((ROOT / "gpu/vk/vk_fg_blended.h").exists(), "gpu/vk/vk_fg_blended.h does not exist")
    run, out = run_c(cc, ROOT)
    check(run is not None, "the logic test did not compile:\n" + out)
    check(run.returncode == 0 and "PASS" in run.stdout, "the logic test failed:\n" + out)


def test_bites(cc):
    header = read("gpu/vk/vk_fg_blended.h")
    mutations = (
        ("no fingerprint test", "return (fp != 0 && fp == FGBM_BEAM_FINGERPRINT) ? FGBM_BEAM : FGBM_NONE;", "return (void)fp, FGBM_BEAM;"),
        ("the fingerprint alone (no program test)", "    if (!fgbm_beam_program(d->program)) return FGBM_NONE;\n", ""),
        ("no beam index count", " || d->count != FGBM_BEAM_INDICES) return FGBM_NONE;", ") return FGBM_NONE;"),
        ("no arrow depth test rule", "!d->indexed && !d->depth_test && d->count", "!d->indexed && d->count"),
        ("no arrow instance count", "                instances == FGBM_ARROW_INSTANCES)", "                1)"),
        ("an arrow is hashed", "                   ? FGBM_ARROW\n", "                   ? (hash(ctx), FGBM_ARROW)\n"),
        ("per copy for every program", "return fgbm_arrow_program(key); }", "return 1; }"),
        ("no index cap", "if ((uint64_t)count * isz > FGBM_CAP) return 0;", ""),
        ("no vertex cap", "if (n > FGBM_CAP) return 0;", ""),
        ("no vertex below 0 guard", " || (int64_t)lo + base_vertex < 0", ""),
        ("no stride test", "!has_stream || !stride ||", "!has_stream ||"),
        ("tolerance not masked", "    tolerance &= 0x3fffffffu;\n", ""),
        ("no depth write test", "|| d->depth_write", ""),
        ("no ui tag test", "|| d->ui_tag", ""),
        ("hash asked before the shape", "if (!d->list || d->strip || !d->indexed || instances != 1 || !d->depth_test || d->count != FGBM_BEAM_INDICES) return FGBM_NONE;\n", ""),
        ("a copy's vertex past its span stores", "if (span && s >= span) return 0;", ""),
        ("the copy number ignored", "const uint32_t at = s + span * rel;", "const uint32_t at = s;"),
        ("the span lost in the word", "*word = address | (uint64_t)span << FGBM_WORD_SPAN_SHIFT;", "*word = address;"),
        ("behind kept", "return !behind;", "return behind || 1;"),
        ("a kept draw leaves the capture frame stale", "return kept ? now : capture_frame;", "return capture_frame;"),
        ("the chain keeps the new kind", "return !ui && !blended;", "return !ui;"),
        ("the cover keeps nothing", "if (!thr_milli) return 1;", "if (!thr_milli) return 0;"),
        ("the cover compares one channel", "fgbm_cover_diff(b[1], a[1], t) || fgbm_cover_diff(b[2], a[2], t)", "0"),
        ("the cover's threshold is not exclusive", "return (d > t) ? 1 : 0;", "return (d >= t) ? 1 : 0;"),
        ("the cover's difference is signed", "const float d = a > b ? a - b : b - a;", "const float d = a - b;"),
    )
    for name, good, bad in mutations:
        check(good in header, "the header has no '%s' to mutate (%s)" % (good, name))
        run, out = run_c(cc, ROOT, header.replace(good, bad, 1))
        check(run is not None, "the mutated header (%s) did not compile:\n%s" % (name, out))
        check(run.returncode != 0 and "FAIL line" in run.stdout, "the logic test stays green on a header with %s" % name)


def fingerprint_pins(draw):
    """The renderer's half: what blended_mesh_fingerprint reads, through the header's runs, and that a failed guest read or an
    index range that cannot be found gives 0 (not selected)"""
    bad = []
    start = draw.find("static unsigned long long blended_mesh_fingerprint(")
    if start < 0:
        return ["blended_mesh_fingerprint is not in vk_draw.cpp"]
    body = draw[start:]
    body = body[:body.index("\n}\n")]
    if "fgbm_index_run(" not in body or "fgbm_vertex_run(" not in body:
        bad.append("the fingerprint's runs do not come from fgbm_index_run and fgbm_vertex_run")
    if len(re.findall(r"if \(!host->gpu_read\([^\n]*\)\) return 0;", body)) != 2 or body.count("gpu_read(") != 2:
        bad.append("a failed guest read (index run or vertex run) does not give 0")
    if not re.search(r"if \(!dlss_actor::index_range\([^\n]*\)\) return 0;", body):
        bad.append("an index range that cannot be found does not give 0")
    if not re.search(r"if \(!fgbm_index_run\([^\n]*\)\) return 0;", body) or not re.search(r"if \(!fgbm_vertex_run\([^\n]*\)\) return 0;", body):
        bad.append("a refused run does not give 0")
    if "return fgbm_fingerprint(" not in body:
        bad.append("the fingerprint is not fgbm_fingerprint's")
    return bad


def test_fingerprint_pins():
    draw = read("gpu/vk/vk_draw.cpp")
    check(not fingerprint_pins(draw), "; ".join(fingerprint_pins(draw)))
    # the pins bite
    for what, good, bad in (
            ("the index read ignored", "if (!host->gpu_read(d.ibuf + at, ib.data(), bytes)) return 0;", "host->gpu_read(d.ibuf + at, ib.data(), bytes);"),
            ("the vertex read ignored", "if (!host->gpu_read(s.vbuf[0].address + from, vb.data(), len)) return 0;",
             "host->gpu_read(s.vbuf[0].address + from, vb.data(), len);"),
            ("the vertex run unchecked", "if (!fgbm_vertex_run(", "if (fgbm_vertex_run("),
            ("the index range unchecked", "if (!dlss_actor::index_range(ib.data(), d.count, d.itype, s.restart != 0, &lo, &hi)) return 0;",
             "dlss_actor::index_range(ib.data(), d.count, d.itype, s.restart != 0, &lo, &hi);")):
        check(good in draw, "vk_draw.cpp has no '%s' to mutate" % good)
        check(len(fingerprint_pins(draw.replace(good, bad, 1))) >= 1, "the renderer pin stays quiet with %s" % what)
    check("under 64 KiB" not in draw and "over 64 KiB" in draw, "the 64 KiB rule is not documented at the renderer")
    # the short circuit: the switch and the draw's state come before the scene and motion questions
    blended = draw[draw.index("static int blended_motion_draw("):]
    blended = blended[:blended.index("\n}\n")]
    check(blended.index("framegen_blended_motion_on()") < blended.index("temporal_scene_size(") < blended.index("temporal_capture_wanted()"),
          "blended_motion_draw asks the scene and motion questions before the switch")
    check(blended.index("return FGBM_NONE;") < blended.index("fgbm_select("), "blended_motion_draw has no early return before the selection")


def test_wiring():
    draw = read("gpu/vk/vk_draw.cpp")
    check('#include "vk_fg_blended.h"' in draw, "vk_draw.cpp does not include the header")
    body = draw[draw.index("static int blended_motion_draw("):]
    body = body[:body.index("\n}\n")]
    check("fgbm_select(" in body, "blended_motion_draw does not select through fgbm_select")
    temporal = read("gpu/vk/vk_temporal.cpp")
    check('#include "vk_fg_blended.h"' in temporal and "fgbm_chain_keeps(k.k.ui, k.k.blended)" in temporal,
          "vk_temporal.cpp's split does not go through fgbm_chain_keeps")
    check("fgbm_capture_stale(frame, s.capture_frame, s.captured.size())" in temporal and
          "s.capture_frame = fgbm_capture_frame_after_take(s.capture_frame, now, !s.captured.empty());" in temporal,
          "the stale-capture rule does not go through the header's functions")
    shader = read("gpu/vk/shaders/dlss_actor.frag")
    check("vk_fg_blended.h" in shader, "the shader does not name the header as its twin")
    # only the blended batch gets the pipeline with the second attachment, and the scene's depth stays sampled
    check("layout(location = 1) out float depth_out;" in shader and "data.w[88]" in shader, "the shader does not write the depth from word 88")
    check("kDepthPercentWord = 88" in read("gpu/vk/dlss_actor.h"), "the head's depth word is not 88")
    check("VK_BLEND_OP_MAX" in temporal and "ba[1].blendEnable = VK_TRUE" in temporal, "the depth attachment is not blended with MAX")
    check("depth_wanted ? s.capture_depth : s.capture" in temporal and "dlss_actor::kModeUi))" in temporal,
          "the depth pipeline is not for the blended batch alone")


BACKEND = "gpu/vk/eden/shader_recompiler/"


def copy_pins(special, emit, context, context_h, shader, draw, temporal, header):
    """The per-copy capture's wiring. Every program but the listed ones is translated as it always was: the flag is off for them,
    and with it off the stage is emitted by the code that was there before (the else branch, the same three operations).
    One word for the address and the span, one record a copy, one area"""
    bad = []
    if "    } else {\n        wanted = ctx.OpLogicalAnd(ctx.U1, ctx.OpINotEqual(ctx.U1, address, zero), ctx.OpULessThan(ctx.U1, slot, count));\n    }" not in special:
        bad.append("the capture store without the flag is not the original expression")
    if "if (ctx.wants_capture_instances) {" not in special:
        bad.append("the per-copy store is not behind wants_capture_instances")
    if "Id slot{own};" not in special or "Id address{word};" not in special:
        bad.append("the single-instance slot is not the vertex's own, the address the word as it is")
    if "const Id span{ctx.OpUConvert(ctx.U32[1], ctx.OpShiftRightLogical(ctx.U64, word, ctx.Const(48u)))};" not in special:
        bad.append("the span is not the word's bits from 48")
    if "ctx.Constant(ctx.U64, u64{0xffffffffffffull})" not in special:
        bad.append("the address is not the word's low 48 bits")
    if "wants_capture_instances = runtime_info.capture_instances;" not in context:
        bad.append("the context takes the flag from somewhere else than RuntimeInfo::capture_instances")
    if "    if (wants_capture_instances) {\n        if (profile.support_vertex_instance_id) {" not in context:
        bad.append("the copy number's built-ins are declared for programs without the flag")
    if "bool wants_capture_instances{};" not in context_h:
        bad.append("the context has no wants_capture_instances")
    if "ctx.wants_capture_instances) {" not in emit:
        bad.append("the draw parameters capability does not follow the flag")
    if "vrt.capture_instances = capture && fgbm_per_copy_program(p.key);" not in shader:
        bad.append("the translation does not set capture_instances from the per-copy list alone")
    if "getenv" in shader[shader.index("vrt.capture_instances"):shader.index("vrt.capture_instances") + 120]:
        bad.append("capture_instances has a switch")
    if "if (kind == FGBM_ARROW && d.instances >= 2 && fgbm_per_copy_program(p.key)) k.instances = d.instances;" not in draw:
        bad.append("only a listed program's instanced draw asks for copies")
    if "if (slot.span && !fgbm_word_pack(slot.address, slot.span, &word)) word = 0;" not in draw:
        bad.append("the pushed word does not carry the span through fgbm_word_pack")
    if "const int copies = k.blended && k.instances >= 2 && k.instances <= 8 ? k.instances : 1;" not in temporal:
        bad.append("the copies are not for a blended instanced draw alone")
    if "out->span = copies > 1 ? n : 0;" not in temporal:
        bad.append("a single copy hands out a span")
    if "ci.address = c.address + (uint64_t)i * n * 16;" not in temporal or "s.captured.push_back(ci);" not in temporal:
        bad.append("a record is not made for each copy at its part of the area")
    if "(c.k.no_depth ? blended_ui : blended_draws).push_back(r)" not in temporal:
        bad.append("a draw that tested no depth is not in the UI batch")
    if "f.motion, dlss_actor::kModeUi, depth_wanted ? f.depth : VK_NULL_HANDLE, depth_percent, &cover))" not in temporal:
        bad.append("the UI batch of the blended draws is not drawn with the UI rule and the depth")
    if "const float depth_percent = 25.0f;" not in temporal:
        bad.append("the blended draws' depth is not written at 25 percent")
    if "f.motion, dlss_actor::kModeFront, depth_wanted ? f.depth : VK_NULL_HANDLE, depth_percent, &cover))" not in temporal:
        bad.append("the front batch of the blended draws is not drawn with the depth and its percent")
    if "k.no_depth = !s.ds.dt;" not in draw:
        bad.append("the draw's depth test is not what picks the batch")
    if "return fgbm_arrow_program(key); }" not in header:
        bad.append("the per-copy list is not the arrows'")
    return bad


def test_copy_pins():
    files = [read(BACKEND + "backend/spirv/emit_spirv_special.cpp"), read(BACKEND + "backend/spirv/emit_spirv.cpp"),
             read(BACKEND + "backend/spirv/spirv_emit_context.cpp"), read(BACKEND + "backend/spirv/spirv_emit_context.h"),
             read("gpu/vk/vk_shader.cpp"), read("gpu/vk/vk_draw.cpp"), read("gpu/vk/vk_temporal.cpp"), read("gpu/vk/vk_fg_blended.h")]
    check(not copy_pins(*files), "; ".join(copy_pins(*files)))
    mutations = (
        (0, "    } else {\n        wanted = ctx.OpLogicalAnd(ctx.U1, ctx.OpINotEqual(ctx.U1, address, zero), ctx.OpULessThan(ctx.U1, slot, count));",
            "    } else {\n        wanted = ctx.OpLogicalAnd(ctx.U1, ctx.OpINotEqual(ctx.U1, address, zero), ctx.OpULessThan(ctx.U1, slot, count + 1u));"),
        (0, "if (ctx.wants_capture_instances) {", "if (true) {"),
        (0, "Id slot{own};", "Id slot{ctx.Const(0u)};"),
        (0, "ctx.Const(48u)", "ctx.Const(32u)"),
        (2, "wants_capture_instances = runtime_info.capture_instances;", "wants_capture_instances = true;"),
        (2, "    if (wants_capture_instances) {\n        if (profile.support_vertex_instance_id) {", "    if (true) {\n        if (profile.support_vertex_instance_id) {"),
        (4, "capture && fgbm_per_copy_program(p.key);", "capture;"),
        (5, "if (kind == FGBM_ARROW && d.instances >= 2 && fgbm_per_copy_program(p.key))", "if (d.instances >= 2)"),
        (5, "if (slot.span && !fgbm_word_pack(slot.address, slot.span, &word)) word = 0;", ""),
        (6, "k.blended && k.instances >= 2 && k.instances <= 8 ? k.instances : 1;", "k.instances;"),
        (6, "out->span = copies > 1 ? n : 0;", "out->span = n;"),
        (6, "(c.k.no_depth ? blended_ui : blended_draws).push_back(r)", "blended_draws.push_back(r)"),
        (6, "const float depth_percent = 25.0f;", "const float depth_percent = 0.0f;"),
        (6, "f.motion, dlss_actor::kModeFront, depth_wanted ? f.depth : VK_NULL_HANDLE, depth_percent, &cover))", "f.motion, dlss_actor::kModeFront, depth_wanted ? f.depth : VK_NULL_HANDLE, 0.0f, &cover))"),
        (7, "return fgbm_arrow_program(key); }", "return fgbm_arrow_program(key) || fgbm_beam_program(key); }"),
    )
    for at, good, bad in mutations:
        check(good in files[at], "no '%s' to mutate" % good)
        changed = list(files)
        changed[at] = files[at].replace(good, bad, 1)
        check(len(copy_pins(*changed)) >= 1, "the copy pins stay quiet with '%s' changed" % good)


def cover_problems(shader, temporal, draw, head, header):
    """What is missing from the painted pixels' wiring (empty: all there)."""
    bad = []
    pins = (
        (head, "kCoverWord = 89", "the head's cover word is not 89"),
        (head, "kHeadWords = 90", "the head is not 90 words"),
        (shader, "layout(binding = 2) uniform sampler2D cover_before;", "the shader's before picture is not binding 2"),
        (shader, "layout(binding = 3) uniform sampler2D cover_after;", "the shader's after picture is not binding 3"),
        (shader, "const uint cover = data.w[89];", "the shader's threshold is not word 89"),
        (shader, "if (cover != 0u) {", "the shader's discard is not behind the threshold"),
        (shader, "gl_FragCoord.xy / size", "the shader does not scale the fragment's place to the scene's"),
        (shader, "abs(textureLod(cover_after, uv, 0.0).rgb - textureLod(cover_before, uv, 0.0).rgb)", "the shader does not compare the two pictures"),
        (shader, "all(lessThanEqual(d, vec3(float(cover) * 0.001)))", "the shader's rule is not fgbm_cover_keep's"),
        (header, "fgbm_cover_keep", "the header has no cover rule"),
        (temporal, "bindingCount = 4", "the redraws' layout has no two more pictures"),
        (temporal, "std::memcpy(head + dlss_actor::kCoverWord, &cover->threshold, 4);", "begin_redraw does not write the threshold"),
        (temporal, "fgbm_cover_first(c.frame, now)", "the copy is not made once a frame"),
        (temporal, "bool temporal_cover_copy(VkCommandBuffer cmd,", "no copy of the scene's colour"),
        (temporal, "cover_take(cmd);", "the picture after the draws is not taken with the captures"),
        (temporal, "if (cover_copy_after(cmd, c, s)) ++c.afters_at_take;", "the copy at the take is not the counted fallback"),
        (temporal, "if (!cover_copy_after(cmd, c, s)) return false;\n    ++c.afters;", "the run's end copy is not counted"),
        (temporal, "if (!s || s->scene != color || s->level != level || s->layer != layer) return false;", "the run's end is not for the same target only"),
        (temporal, "c.run_open.store(true, std::memory_order_relaxed);", "a selected draw does not open the run"),
        (temporal, "const CoverSlot* k = cover_find(c, f.frame);", "the redraw does not look up the pair of the frame its captures came from"),
        (temporal, "constexpr int kCoverRing = 3;", "the pairs are not a ring"),
        (temporal, "if (key != texture_frame_no()) return (void)++c.late_take;", "an after picture of a later frame is not refused and counted"),
        (temporal, "else ++c.bound, cover.before = k->before.view", "the bound case is not counted"),
        (temporal, "++c.no_copy;", "a frame with no copy is not counted"),
        (temporal, "static void cover_take(VkCommandBuffer cmd) {", "the take-time fallback has no function of its own"),
        (temporal, "the selected draws are redrawn whole", "a copy that cannot be made does not say why once"),
        (head, "kCoverThreshold = 4", "the threshold is not the named constant 4"),
        (temporal, "std::string cover_found()", "the log does not tell what the redraws found"),
        (temporal, '", images missing " +', "the log line's text is not a whole string (images missing)"),
        (temporal, '" cover " + std::to_string(', "the log line has no cover"),
        (temporal, "copies ", "the log line has no copies"),
        (draw, "cover_scene_draw(cmd, p, s, d, at, topo);", "the draw does not ask for the copy"),
    )
    for text, pin, why in pins:
        if pin not in text:
            bad.append(why)
    # the batches: the pieces' own stay uncovered, the two blended ones are given the pictures
    calls = [m.start() for m in re.finditer(r"begin_redraw\(cmd,", temporal)]
    covered = [i for i in calls if "&cover" in temporal[i:temporal.find(";", i)]]   # (the statement the call is in)
    if len(calls) < 3 or len(covered) != 2:
        bad.append("the pictures are not given to exactly the two blended batches (%d of %d)" % (len(covered), len(calls)))
    # the copy is outside a pass: the pass is ended before it, and only for a draw the rule selects
    m = re.search(r"static void cover_scene_draw\(.*?\n}\n", draw, re.S)
    if not m:
        bad.append("the draw's cover function is missing")
    else:
        body = m.group(0)
        order = [body.find(x) for x in ("blended_motion_draw(", "temporal_cover_due(", "end_pass(cmd);", "temporal_cover_copy(")]
        if min(order) < 0 or order != sorted(order):
            bad.append("the cover function does not select, claim the frame, end the pass and copy in that order")
        # the run's end: after the selected draws' branch (which returns), a draw into the same target that is not selected ends the
        # pass and copies the picture after
        ret = body.find("return;", body.find("temporal_cover_selected("))
        end = body.find("temporal_cover_run_end(")
        brk = body.find("end_pass(cmd);", end)
        cp = body.find("temporal_cover_after_copy(cmd)")
        if min(ret, end, brk, cp) < 0 or not ret < end < brk < cp:
            bad.append("the cover function does not copy the picture after at a draw that is not selected, after the selected branch, "
                       "with the pass ended first")
    # the take-time fallback runs before every take of the captures
    takes = [m.start() for m in re.finditer(r"\(void\)take_captures\(\);|= take_captures\(\)", temporal)]
    falls = [i for i in takes if "cover_take(cmd);" in temporal[max(0, i - 200):i]]
    if len(takes) != 4 or len(falls) != len(takes):
        bad.append("the take-time fallback does not come before the captures' takes (%d of %d)" % (len(falls), len(takes)))
    # no switch: the threshold is a constant
    cut = temporal[temporal.find("static void cover_take"):][:600] if "static void cover_take" in temporal else ""
    if "getenv" in cut or "RX_VK_FG_BLENDED_" + "COVER" in temporal:
        bad.append("the cover has a switch")
    # no write before the discard
    d = shader.find("if (cover != 0u) {")
    w = shader.find("const float percent = uintBitsToFloat(data.w[88]);")
    if d < 0 or w < 0 or d > w:
        bad.append("the shader writes before it covers")
    return bad


def test_cover():
    names = ("gpu/vk/shaders/dlss_actor.frag", "gpu/vk/vk_temporal.cpp", "gpu/vk/vk_draw.cpp", "gpu/vk/dlss_actor.h", "gpu/vk/vk_fg_blended.h")
    texts = [read(f) for f in names]
    check(not cover_problems(*texts), "; ".join(cover_problems(*texts)))
    shader, temporal, draw, head, header = texts
    # the guard bites
    check(len(cover_problems(shader.replace("if (cover != 0u) {", "if (cover != 1u) {"), temporal, draw, head, header)) >= 1,
          "the cover check stays quiet with the discard behind another test")
    moved = shader.replace("const float percent = uintBitsToFloat(data.w[88]);", "", 1).replace("const uint cover = data.w[89];", "const float percent = uintBitsToFloat(data.w[88]);\n    const uint cover = data.w[89];", 1)
    check(len(cover_problems(moved, temporal, draw, head, header)) >= 1, "the cover check stays quiet with a write before the discard")
    check(len(cover_problems(shader, temporal.replace("&cover", "nullptr", 1), draw, head, header)) >= 1,
          "the cover check stays quiet with a batch not given the pictures")
    check("end_pass(cmd);   // (the copy is not made in a pass)" in draw, "the cover function's pass break is not where the check looks")
    check(len(cover_problems(shader, temporal, draw.replace("end_pass(cmd);   // (the copy is not made in a pass)", ""), head, header)) >= 1,
          "the cover check stays quiet without the pass break")
    check(len(cover_problems(shader, temporal.replace("fgbm_cover_first(c.frame, now)", "true"), draw, head, header)) >= 1,
          "the cover check stays quiet with a copy every draw")
    check(len(cover_problems(shader, temporal.replace("cover_find(c, f.frame)", "cover_find(c, c.frame)"), draw, head, header)) >= 1,
          "the cover check stays quiet when the redraw takes the newest pair, not its frame's")
    check(len(cover_problems(shader, temporal.replace("++c.no_copy;", ""), draw, head, header)) >= 1,
          "the cover check stays quiet when a frame with no copy is not counted")


def fallback_problems(temporal):
    """The cover's fallback: a copy that cannot be made says why, once, and the draws are redrawn whole."""
    bad = []
    tell = temporal.find("void cover_tell(Cover& c, const char* why) {")
    body = temporal[tell:temporal.find("\n}\n", tell)] if tell >= 0 else ""
    if "if (c.told) return;" not in body or "c.told = true;" not in body or "are redrawn whole" not in body:
        bad.append("cover_tell does not log once")
    # every place that makes one of the pair's images names its failure
    lines = [l for l in temporal.splitlines() if re.search(r"\bmake_image\(\s*c?s?->?(before|after)|make_image\(cmd, s->(before|after)", l)]
    if len(lines) != 2:
        bad.append("expected 2 make_image calls for the pair, found %d" % len(lines))
    for name, a, b in (("after", "bool cover_copy_after(", "\n}\n"), ("before", "bool temporal_cover_copy(", "\n}\n")):
        i = temporal.find(a)
        seg = temporal[i:temporal.find(b, i)] if i >= 0 else ""
        m = seg.find("make_image(")
        if m < 0 or "cover_tell(" not in seg[m:seg.find(";", seg.find("return", m))]:
            bad.append("the picture %s's failure does not say why" % name)
    return bad


def test_fallback():
    temporal = read("gpu/vk/vk_temporal.cpp")
    check(not fallback_problems(temporal), "; ".join(fallback_problems(temporal)))
    check(fallback_problems(temporal.replace("if (c.told) return;", "", 1)), "the fallback check stays quiet when it logs every time")
    check(fallback_problems(temporal.replace('return cover_tell(c, "its picture after was not made"), false;', "return false;", 1)),
          "the fallback check stays quiet when the after picture's failure is silent")
    check(fallback_problems(temporal.replace('return cover_tell(c, "its picture before was not made"), false;', "return false;", 1)),
          "the fallback check stays quiet when the before picture's failure is silent")


def test_cover_run_end():
    names = ("gpu/vk/shaders/dlss_actor.frag", "gpu/vk/vk_temporal.cpp", "gpu/vk/vk_draw.cpp", "gpu/vk/dlss_actor.h", "gpu/vk/vk_fg_blended.h")
    shader, temporal, draw, head, header = [read(f) for f in names]
    texts = (shader, temporal, draw, head, header)
    check(not cover_problems(*texts), "; ".join(cover_problems(*texts)))
    # the guard bites on each part of the run's end
    check(len(cover_problems(shader, temporal, draw.replace("(void)temporal_cover_after_copy(cmd);", ""), head, header)) >= 1,
          "the cover check stays quiet when no copy is made at the run's end")
    check(len(cover_problems(shader, temporal, draw.replace("temporal_cover_run_end(at.color[0]", "(at.color[0]", 1), head, header)) >= 1,
          "the cover check stays quiet when every draw copies, not the one after a selected draw")
    check(len(cover_problems(shader, temporal.replace("s->scene != color || ", ""), draw, head, header)) >= 1,
          "the cover check stays quiet when another target's draw can end the run")
    check(len(cover_problems(shader, temporal.replace("++c.afters_at_take", ""), draw, head, header)) >= 1,
          "the cover check stays quiet when the fallback copy is not counted")


def cover_rule_problems(temporal, draw):
    """The cover's run-end, take-time and claim rules, each pinned inside the function that holds it (empty: all there)."""
    bad = []

    def body(text, head):
        i = text.find(head)
        return text[i:text.find("\n}\n", i)] if i >= 0 else ""

    rules = (
        # (function, the text, what breaks without it)
        (temporal, "bool temporal_cover_run_end(", "    c.run_open.store(false, std::memory_order_relaxed);\n    return c.frame == texture_frame_no();",
         "the run's end does not close the run, or does not answer for its own frame only"),
        (temporal, "bool temporal_cover_run_end(", "    return c.frame == texture_frame_no();", "the run's end is not for the frame being recorded only"),
        (temporal, "bool temporal_cover_run_end(", "    c.run_open.store(false, std::memory_order_relaxed);", "the run's end leaves the run open"),
        (temporal, "void temporal_cover_selected(", "s->layer == layer && c.frame == texture_frame_no())",
         "a selected draw opens a run in a frame other than the one claimed"),
        (temporal, "void temporal_cover_selected(", "if (s && s->has_before && s->scene == color",
         "a selected draw opens a run with no picture before"),
        (temporal, "bool temporal_cover_after_copy(", "|| c.frame != texture_frame_no()) return false;", "the run's end copies in a frame other than the claimed one"),
        (temporal, "bool temporal_cover_after_copy(", "!s->has_before", "the run's end copies with no picture before"),
        (temporal, "void cover_after(", "if (!s || !s->has_before || s->has_after || !s->scene) return;",
         "the take-time copy can overwrite a run's end copy, or run with no picture before"),
        (temporal, "void cover_after(", "if (key != texture_frame_no()) return (void)++c.late_take;", "the take-time copy is made in a later frame"),
        (temporal, "bool cover_copy_after(", "if (texture_destroyed_since(s->id, s->noted)) return false;", "a copy is made from a texture that is gone"),
        (temporal, "CoverSlot* cover_claim(", "if (s.frame == ~0ull) { at = &s; break; }", "a claim does not take a free pair first"),
        (temporal, "CoverSlot* cover_claim(", "if (s.frame < at->frame) at = &s;", "a claim does not take the oldest frame's pair"),
        (temporal, "static void cover_take(", "if (k.k.blended) key = k.frame;", "the take-time key is not the last blended capture's frame"),
        (temporal, "static void cover_take(", "cover_after(cmd, key);", "the take-time copy is not asked for"),
        (temporal, "bool temporal_cover_due(", "if (!fgbm_cover_first(c.frame, now)) return false;", "the first draw of a frame is not told by the rule"),
        (draw, "static void cover_scene_draw(", "const int kind = p.captures ? blended_motion_draw(s, d, at, p.key, topo) : (int)FGBM_NONE;",
         "the cover function does not keep to the programs that capture"),
    )
    for text, head, pin, why in rules:
        if pin not in body(text, head):
            bad.append(why)
    # the redraw's count: a pair with a before and no after is counted as such, and ahead of the images missing
    b = temporal.find("if (!k || !k->has_before) ++c.no_copy;")
    n = temporal.find("else if (!k->has_after) ++c.no_after;")
    m = temporal.find("else if (!k->before.view || !k->after.view) ++c.no_image;")
    if min(b, n, m) < 0 or not b < n < m:
        bad.append("the redraw does not tell no copy, no after and no image apart in that order")
    return bad


def test_cover_rules():
    names = ("gpu/vk/vk_temporal.cpp", "gpu/vk/vk_draw.cpp")
    temporal, draw = [read(f) for f in names]
    check(not cover_rule_problems(temporal, draw), "; ".join(cover_rule_problems(temporal, draw)))
    # each rule removed from the real text: the check says so
    muts = (
        (temporal, "    c.run_open.store(false, std::memory_order_relaxed);\n    return c.frame", "    return c.frame", "the run left open"),
        (temporal, "    return c.frame == texture_frame_no();\n}", "    return true;\n}", "the run's end for any frame"),
        (temporal, "s->layer == layer && c.frame == texture_frame_no())", "s->layer == layer)", "a run opened in any frame"),
        (temporal, "if (s && s->has_before && s->scene == color", "if (s && s->scene == color", "a run opened with no picture before"),
        (temporal, "|| c.frame != texture_frame_no()) return false;", ") return false;", "a run's end copy in any frame"),
        (temporal, "!s || !s->has_before || s->has_after || !s->scene", "!s || !s->has_before || !s->scene", "the fallback overwrites"),
        (temporal, "!s || !s->has_before || s->has_after || !s->scene", "!s || s->has_after || !s->scene", "the fallback with no before"),
        (temporal, "else if (!k->has_after) ++c.no_after;", "else if (false) ++c.no_after;", "no after not told"),
        (temporal, "if (s.frame < at->frame) at = &s;", "if (s.frame > at->frame) at = &s;", "newest claimed"),
        (temporal, "if (texture_destroyed_since(s->id, s->noted)) return false;", "", "a gone texture copied"),
        (temporal, "if (k.k.blended) key = k.frame;", "key = k.frame;", "the key from any capture"),
        (draw, "p.captures ? blended_motion_draw(s, d, at, p.key, topo) : (int)FGBM_NONE", "blended_motion_draw(s, d, at, p.key, topo)",
         "programs that do not capture"),
    )
    for text, old, newtext, what in muts:
        check(old in text, "the mutation text for '%s' is not in the source" % what)
        t2, d2 = (text.replace(old, newtext, 1), draw) if text is temporal else (temporal, text.replace(old, newtext, 1))
        check(len(cover_rule_problems(t2, d2)) >= 1, "the rule check stays quiet with %s" % what)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cc", default="gcc")
    args = ap.parse_args()
    test_logic(args.cc)
    test_bites(args.cc)
    test_fingerprint_pins()
    test_wiring()
    test_copy_pins()
    test_cover()
    test_cover_run_end()
    test_fallback()
    test_cover_rules()
    print("PASS: the blended draws' selection, fingerprint, depth rule, chain split and wiring")


main()
