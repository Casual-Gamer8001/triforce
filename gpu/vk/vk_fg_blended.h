/* (Triforce) RX_VK_FG_BLENDED_MOTION: which draws blended over the scene (the hookshot's aiming laser) get a motion of their own in
   a frame generator's inputs, and where they keep it. Plain C so tests/test_fg_blended_motion.py compiles it as it is.
   The renderer (gpu/vk/vk_draw.cpp blended_motion_draw) reads the guest's memory and passes the bytes in; nothing here knows its
   types. The depth rule is the twin of gpu/vk/shaders/dlss_actor.frag's (the shader keeps its own copy: change both together) */
#pragma once
#include <stdint.h>
#include <string.h>

/* The mesh fingerprint: FNV-1a 64 over the index count (4 bytes, little endian), then the index bytes the draw reads, then stream
   0's bytes from the least vertex the indices reach to the greatest. The model's bytes come from the game's files, so the same
   in every run (the addresses are not) */
static inline uint64_t fgbm_fnv(uint64_t h, const void* p, size_t n) {
    const unsigned char* b = (const unsigned char*)p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 0x100000001b3ull;
    return h;
}
static inline uint64_t fgbm_fingerprint(uint32_t count, const void* idx, size_t idx_n, const void* vtx, size_t vtx_n) {
    unsigned char c[4] = {(unsigned char)count, (unsigned char)(count >> 8), (unsigned char)(count >> 16), (unsigned char)(count >> 24)};
    uint64_t h = fgbm_fnv(0xcbf29ce484222325ull, c, sizeof c);
    h = fgbm_fnv(h, idx, idx_n);
    return fgbm_fnv(h, vtx, vtx_n);
}

/* The runs of guest memory a draw's fingerprint reads, from the draw's own numbers. Over 64 KiB (either run) there is no
   fingerprint at all and the draw is not selected (a laser's runs are a few hundred bytes; the lab log hashes a truncated run,
   this does not). The index run: count indices of 1 << itype bytes (itype 0, 1, 2: byte, short, int) from index first, at *off
   bytes past the index buffer, *bytes long; 0 without an index buffer, with another itype or no indices. The vertex run, from the
   least and greatest index the run holds (lo, hi) and the draw's base_vertex: stream 0's bytes of vertices lo + base_vertex to
   hi + base_vertex, at *off bytes past stream 0's address, *len long; 0 without stream 0 or a stride, with hi < lo, with a vertex
   below 0, or over the cap */
#define FGBM_CAP (64u * 1024u)
static inline int fgbm_index_run(int count, int itype, int first, int has_ibuf, uint64_t* off, uint64_t* bytes) {
    if (!has_ibuf || itype < 0 || itype > 2 || count <= 0) return 0;
    const uint64_t isz = 1ull << itype;
    if ((uint64_t)count * isz > FGBM_CAP) return 0;
    *off = (uint64_t)first * isz;
    *bytes = (uint64_t)count * isz;
    return 1;
}
static inline int fgbm_vertex_run(uint32_t lo, uint32_t hi, int base_vertex, uint32_t stride, int has_stream, uint64_t* off,
                                  uint64_t* len) {
    if (!has_stream || !stride || hi < lo || (int64_t)lo + base_vertex < 0) return 0;
    const uint64_t n = ((uint64_t)hi - lo + 1) * stride;
    if (n > FGBM_CAP) return 0;
    *off = (uint64_t)((int64_t)lo + base_vertex) * stride;
    *len = n;
    return 1;
}

/* ((Triforce) RX_VK_FG_BLENDED_MOTION) The list of draws that get a motion of their own. The keys below were read off the game's own
   per-draw log (RX_VK_FG_BLENDED_MOTION_LOG=1: program key, topology, vertices, instance, blend, mesh and index hashes). They are
   measured on one build of the game with its stock shaders and models: a game update, or a shader or model mod, changes a key and
   the draw stops matching (the laser then triples as it did before; nothing else changes).
   What can break the list without a message: a game update; a mod that replaces the laser's shaders or model; a change to how a
   program key is made (vk_shader.cpp hash_bytes, code_key, graphics_key: tests/test_program_keys.py fails then, and every key moves,
   this list's too). To find the entries again: RX_VK_FG_BLENDED_MOTION_LOG=1 while aiming the hookshot, then read the program keys
   and mesh hashes off the per-draw lines. The painted-pixels cover (fgbm_cover_keep, below) depends on the laser's draws being one
   run into the scene's target: the copies are made at a pass break around the run, and where one cannot be made the draws are
   redrawn whole (a line in the log says so once).
   Beam and dot: six programs (the green and red beam and dot, the out-of-range beam and its end), each drawn from the same 12-index
   mesh, told apart from every other draw of those programs by the mesh's fingerprint. Arrows: two programs (over, additive), each a
   non-indexed triangle strip of 4 vertices drawn 4 times, blending on the scene's target with no depth test, told by that shape */
#define FGBM_BEAM_PROGRAMS 6
static const uint64_t fgbm_beam_programs[FGBM_BEAM_PROGRAMS] = {
    0xbf488787375d179cull, /* green beam */
    0xb9b3442adc782a47ull, /* green dot */
    0x1843f6bb3f6cdf37ull, /* red beam */
    0xf5275b95a5d424cfull, /* red dot */
    0x7a7c0b679c4d15e2ull, /* out-of-range beam */
    0xd465d4f187a0cfacull, /* out-of-range beam's end */
};
#define FGBM_BEAM_FINGERPRINT 0x1adac32acaf33319ull
#define FGBM_BEAM_INDICES 12
#define FGBM_ARROW_PROGRAMS 2
static const uint64_t fgbm_arrow_programs[FGBM_ARROW_PROGRAMS] = {
    0x2698668c279a3a12ull, /* arrows, over */
    0xe215273bb4af266cull, /* arrows, additive */
};
#define FGBM_ARROW_VERTICES 4
#define FGBM_ARROW_INSTANCES 4

static inline int fgbm_beam_program(uint64_t key) {
    for (int i = 0; i < FGBM_BEAM_PROGRAMS; i++)
        if (fgbm_beam_programs[i] == key) return 1;
    return 0;
}
static inline int fgbm_arrow_program(uint64_t key) {
    for (int i = 0; i < FGBM_ARROW_PROGRAMS; i++)
        if (fgbm_arrow_programs[i] == key) return 1;
    return 0;
}
/* The programs whose capture stores one record per instance (the arrows' four copies); every other program is translated as it
   always was */
static inline int fgbm_per_copy_program(uint64_t key) { return fgbm_arrow_program(key); }

/* One draw, as the renderer sees it: program (its key); list, strip: the topology; indexed; mesh: a task/mesh stage; indirect;
   instances (0 counts as 1); count: indices (indexed) or vertices; targets: a colour target 0 and a depth in the scene's pass;
   blend: on target 0; depth_test, depth_write; ui_tag: a world-UI draw (UI wins); second: the second draw; retarget: recorded for
   the temporal upscaler's retarget; scene: a scene size and format the chain takes; on: the switch and frame generation on;
   wanted: the chain wanting motion */
struct fgbm_draw {
    uint64_t program;
    int list, strip, indexed, mesh, indirect, instances, count, targets, blend, depth_test, depth_write, ui_tag, second, retarget, scene,
        on, wanted;
};
enum { FGBM_NONE = 0, FGBM_BEAM = 1, FGBM_ARROW = 2 };

/* The selection. The cheap conditions and the program first; a beam or dot then needs its index count, and only then is the mesh's
   fingerprint asked of hash(ctx) (the renderer's guest reads; 0 when a range cannot be read: not selected). An arrow is told by
   its shape and never hashed */
typedef unsigned long long (*fgbm_hash_fn)(void* ctx);
static inline int fgbm_select(const struct fgbm_draw* d, fgbm_hash_fn hash, void* ctx) {
    if (d->mesh || d->indirect || d->instances > 4 || !d->targets || !d->blend || d->depth_write || d->ui_tag || d->second || d->retarget ||
        !d->scene || !d->on || !d->wanted)
        return FGBM_NONE;
    const int instances = d->instances < 1 ? 1 : d->instances;
    if (fgbm_arrow_program(d->program))
        return (d->strip && !d->list && !d->indexed && !d->depth_test && d->count == FGBM_ARROW_VERTICES &&
                instances == FGBM_ARROW_INSTANCES)
                   ? FGBM_ARROW
                   : FGBM_NONE;
    if (!fgbm_beam_program(d->program)) return FGBM_NONE;
    if (!d->list || d->strip || !d->indexed || instances != 1 || !d->depth_test || d->count != FGBM_BEAM_INDICES) return FGBM_NONE;
    const uint64_t fp = hash(ctx);
    return (fp != 0 && fp == FGBM_BEAM_FINGERPRINT) ? FGBM_BEAM : FGBM_NONE;
}

/* The depth rule for a selected draw's pixel: kept where its depth is in front of the scene's or within the tolerance
   (thousandths of the scene's distance) of it, dropped where behind. tolerance: the cameras' buffer's word 66 as it is (the shader
   masks its top two bits, which are debug flags: so does this). here, scene: the game's depth, 0..1; n, f: the camera's
   planes (word 64 and 65 of the cameras' buffer); planes: they are present and a plain perspective (f > n > 0), else the depth's own
   steps (64 of the float's bits) are the tolerance */
static inline int fgbm_depth_keep(float here, float scene, float n, float f, unsigned tolerance, int planes) {
    int behind;
    tolerance &= 0x3fffffffu;
    if (planes && n > 0.0f && f > n) {
        const float zs = n * f / (n + (1.0f - scene) * (f - n));
        const float zh = n * f / (n + (1.0f - here) * (f - n));
        behind = zh - zs > zs * (float)tolerance * 0.001f;
    } else {
        uint32_t h, s;
        memcpy(&h, &here, 4);
        memcpy(&s, &scene, 4);
        behind = h > s && h - s > 64u;
    }
    return !behind;
}

/* The slots handed to the upscaler's own-motion chain: the scene's only. A world-UI piece (ui) and a blended draw (blended) have
   their own kinds, drawn in frame generation's motion pass alone */
static inline int fgbm_chain_keeps(int ui, int blended) { return !ui && !blended; }

/* ((Triforce) RX_VK_FG_BLENDED_MOTION) The stored draws' stale rule (vk_temporal.cpp temporal_capture_draw): a frame went by without
   an upscale taking them, or the list is full. capture_frame is the frame of the list's first draw. A blended draw is recorded
   before the upscale and kept past it (for the present), so the list is not empty at the next frame's first capture; the take
   moves capture_frame on to its own frame when it keeps any, or that frame's first capture would find the list stale and give
   the buffer out again from its start, over the positions the pieces recorded after the upscale are read back from */
#define FGBM_CAPTURE_MOST 32768u
static inline int fgbm_capture_stale(uint64_t frame, uint64_t capture_frame, size_t size) {
    return frame > capture_frame + 1 || size >= FGBM_CAPTURE_MOST;
}
static inline uint64_t fgbm_capture_frame_after_take(uint64_t capture_frame, uint64_t now, int kept) {
    return kept ? now : capture_frame;
}

/* ((Triforce) RX_VK_FG_BLENDED_MOTION) An instanced draw's copies in one capture area (shaders: CapturePosition, emit_spirv_special.cpp,
   is this rule's twin). The push keeps its 16 bytes: the u64 address word holds the address in its low 48 bits and the per-copy span
   (the slots one copy writes) above them; 0 above: one copy, the slot is the vertex's own as it always was. Copy r (its instance
   relative to the draw's first, as the game's own InstanceId is) stores vertex v at slot (v - first) + span * r, below the total
   (the pushed count). The span is never 0 for a captured copy, and a copy's vertices past its span store nothing (they would be
   the next copy's slots) */
#define FGBM_WORD_ADDRESS 0xffffffffffffull
#define FGBM_WORD_SPAN_SHIFT 48
#define FGBM_WORD_SPAN_MAX 0xffffu
static inline int fgbm_word_pack(uint64_t address, uint32_t span, uint64_t* word) {
    if (span > FGBM_WORD_SPAN_MAX || (address & ~FGBM_WORD_ADDRESS)) return 0;
    *word = address | (uint64_t)span << FGBM_WORD_SPAN_SHIFT;
    return 1;
}
static inline uint64_t fgbm_word_address(uint64_t w) { return w & FGBM_WORD_ADDRESS; }
static inline uint32_t fgbm_word_span(uint64_t w) { return (uint32_t)(w >> FGBM_WORD_SPAN_SHIFT); }
static inline int fgbm_capture_slot(uint32_t vertex_index, uint32_t first, uint32_t span, uint32_t rel, uint32_t total, uint32_t* slot) {
    const uint32_t s = vertex_index - first;
    if (span && s >= span) return 0;
    const uint32_t at = s + span * rel;
    if (at >= total) return 0;
    *slot = at;
    return 1;
}

/* ((Triforce) RX_VK_FG_BLENDED_MOTION) The painted pixels of the blended draws: the scene's colour is copied once before the frame's
   first selected draw and once after the run of them, and a fragment of a blended batch is kept only where the two differ by more
   than the threshold (thousandths of the range) in some channel; where they do not, the draws painted nothing (the corners of a quad
   the draws blend to nothing) and the pixel keeps the scene's own motion. gpu/vk/shaders/dlss_actor.frag is the keep rule's twin
   (change both together). A threshold of 0 keeps every fragment (no cover). fgbm_cover_first: the copy before is made once a frame
   (stamp: the frame of the last copy) */
static inline int fgbm_cover_first(uint64_t stamp, uint64_t now) { return stamp != now; }
static inline int fgbm_cover_diff(float b, float a, float t) {
    const float d = a > b ? a - b : b - a;
    return (d > t) ? 1 : 0;
}
static inline int fgbm_cover_keep(const float* b, const float* a, uint32_t thr_milli) {
    if (!thr_milli) return 1;
    const float t = (float)thr_milli * 0.001f;
    return fgbm_cover_diff(b[0], a[0], t) || fgbm_cover_diff(b[1], a[1], t) || fgbm_cover_diff(b[2], a[2], t);
}
