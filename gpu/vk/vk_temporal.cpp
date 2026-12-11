// (hookshot) A temporal upscaler in place of OoT's gameplay upscale network: the frame chain (vk_temporal.h), shared by the
// engines that draw with it, NVIDIA DLSS (vk_dlss.cpp), AMD FSR 4 (vk_fsr4.cpp) and ((Triforce) Intel XeSS (vk_xess.cpp).
// The chain is hckrman101's, from their NVIDIA DLSS (#841): the camera, the inputs pass, the actor motion and the jitter's
// state, moved here from vk_dlss.cpp unchanged in what they do, so that DLSS and FSR share them.
//
// OoT has no temporal upscaler of its own: its scene is drawn at a lower size and a network of its own (the program
// fd029a317a9a4b94 at 3/4, another for each other share; one dispatch, cooperative matrices) scales it up, from the
// square root of the scene's tonemapped colour, into the frame's B10G11R11 picture (before the HUD). Here that dispatch is replaced:
//  - the scene's camera is taken from the draws into the scene's colour target: their vertex stage's uniform buffer 3
//    holds the target's size at 0x120, this frame's view-projection at 0x30 (row major, clip = M * position; the projection's w row ends -1, 0 at 0xa8). The largest such target in a frame is
//    the scene (reflections and half-size passes have the same layout). The scene's depth is that draw's depth target.
//  - shaders/dlss_prep.comp makes the engine's inputs at the render size: the colour as the network samples it (LDR), the
//    depth, and motion vectors from the depth reprojected through the two cameras. The game has no motion vectors of its
//    own (no velocity target: the scene pass draws into one B10G11R11 target, and its upscale network samples the colour alone),
//    so that is the camera's motion, and what moves by itself would ghost. The scene camera's sub-pixel jitter
//    (nx2/oot_jitter.py, while an engine draws) is read back from its projection, given to the engine and taken off the motion.
//  - actor motion (actor_motion, shaders/dlss_actor.vert): the skinned draws into the scene (vk_draw.cpp's skin_check:
//    Link, the other characters, the animals, what the game animates with bones) are drawn again over that motion, each
//    vertex skinned with this frame's bones and the frame before's, so their pixels get their own motion. Their poses are
//    copied on the GPU from where the game has them into two buffers that take turns; a pixel is the draw's where its depth is
//    the scene's (its distance within RX_VK_DLSS_ACTOR_TOL thousandths of the scene's, default 10: 1%). What moves without bones (particles, water, foliage moved in
//    its vertex shader, mesh-shader draws) keeps the camera's motion. RX_VK_DLSS_ACTORS=0: camera motion alone.
//    That is the fallback now (RX_VK_DLSS_ACTORS=bones): by default every plain draw of triangles into the scene is drawn
//    again from the positions its own vertex stage stored as the game drew it (capture_motion, shaders/dlss_capture.vert):
//    the shader recompiler gives every plain vertex stage a store of its final position at a pushed address
//    (RuntimeInfo::capture_position; vk_draw.cpp push_capture asks temporal_capture_draw for a slot), into a buffer of the
//    frame's (a ring of kCaptureBuffers). The frame before's positions of the same draw (dlss_actor::key) give the motion,
//    exactly what the game's shader did: bones, waves along normals, morphs, rigid objects moving. The same depth test.
//  - the engine scales them to the output's size; shaders/dlss_out.comp squares that back to linear colour into the
//    network's output.
// Anything unexpected (no camera this frame, other sizes, the engine not there or failing) leaves the network to run, the
// reason in the log when it changes.
//
// The Insert menu's Upscaler row (opts.dlss, upscaler_rows.h) chooses the engine; RX_VK_DLSS=1 / 2 (DLSS, DLAA) or
// RX_VK_FSR4=1 / 2 (FSR 4, its native anti-aliasing) or ((Triforce) RX_VK_XESS=1 / 2 (Intel XeSS, its Native AA) over it,
// and =0 takes that engine out for the run. AMD FSR 3.1
// (vk_fsr3.cpp, the row's value 3, 6 for its Native AA, or RX_VK_FSR=1 / 2) has inputs of its own (vk_fsr3_inputs.cpp):
// while it upscales, this chain stands aside, but for ((Triforce, FSR3-03) temporal_motion_wanted) what moves by itself:
// the draws store their positions as for an engine, and the chain draws them again into FSR's motion (fsr3_motion:
// temporal_fsr3_motion in place of the upscale's dispatch, pre_fsr3 before the bloom).
//  - ((Triforce) RX_VK_FG_WORLD_HUD) a tagged piece of the world's UI (a speech bubble, host/hos_ui_tag.h) over near
//    scenery has a motion of its own: the scene's behind it differs from the bubble's by 40-90 px, a 20-45 px error in a made
//    frame. With the world HUD on and a frame generator reading the motion, its first draw stores its positions too (vk_draw.cpp
//    push_capture; CaptureDraw::ui), kept apart from the scene's (take_captures leaves them in the list, stamped with their frame),
//    and ui_motion draws them at the present, after the HUD stage of their own frame (12b: a bubble is recorded there, after the
//    upscale's take) and right before the frame generator reads its motion (vk_framegen.cpp fsr3fi_frames),
//    over the whole quad with no depth test, into the motion of the frame generator's inputs ONLY: never the chain's own, never
//    what an upscaler reads. A piece with no match the frame before (its key) writes nothing; one stamped with another frame is
//    refused. Depth is not touched: the bubble's pixels keep the scene's depth behind them in what the generator is given. The
//    risk: a bubble in front of the scene is taken for the scene at its edges by depth aware logic (FSR 3.1's disocclusion check
//    reads that depth), where it was without them the same, with the scene's motion.
//  - ((Triforce) RX_VK_FG_BLENDED_MOTION) a draw blended over the scene that tests depth and writes none (the hookshot's aiming
//    laser) has no motion of its own for the upscaler (the 11-26 rule: vk_draw.cpp own_motion), so a frame generator moved its
//    pixels with the scene behind them, and a turn of the camera doubled the line in made frames. It is stored and kept apart
//    as the UI pieces are (CaptureDraw::blended; take_captures leaves it in the list), and ui_motion draws it at the same
//    present, in a batch of its own after the pieces', into the frame generator's motion only, from its positions this frame and
//    the frame before's of its own kind (blended_before: never a bubble's), where it is nearer than the scene's depth or within
//    the tolerance of it (dlss_actor.h kModeFront). The upscaler's list, slots and motion are as without it.
// RX_VK_DLSS_DEBUG=motion: the motion vectors shown instead of the picture (|x|, |y| over 16 px as red and green, the actors'
// in it); =characters: a grey picture, blue where a draw moves by itself (not as the camera moves what is there: a still
// character is grey), brighter the further apart, up to 8 px; =alternate: every other frame the game's own upscale (a test's reference beside the engine's). (The names are
// DLSS's from before FSR came: they apply to either engine.)
#include "vk_temporal.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "capture_tables.h"   // ((Triforce, the upscaler audit's UPS-02) the stored draws' tables, kept from frame to frame)
#include "dlss_actor.h"
#include "dlss_checks.h"
#include "dlss_math.h"
#include "fg_motion.h"   // ((Triforce, 12-05) native: RX_VK_FG_NATIVE_OWN_MOTION, temporal_scene_size)
#include "flat_map.h"   // ((Triforce, 12-03) index_ranges)
#include "redraw_state.h"    // ((Triforce, the upscaler audit's UPS-03) what a redraw still has to set)
#include "framegen_rows.h"   // ((Triforce) pose_of, camera_cut: a camera cut starts a new history)
#include "fsr3_math.h"       // ((Triforce, FSR4-10) jitter_phases: AMD's jitter length, for FSR 4 too)
#include "stream_order.h"
#include "temporal_jitter.h"   // ((Triforce) the host's jitter, one whole sample
#include "temporal_rules.h"   // ((Triforce, FSR4-1, FSR4-2) Retry, native_at)
#include "sharpen_rules.h"    // ((Triforce, S1, S8) the Sharpness row as the engines', the texture LOD bias)
#include "upscaler_rows.h"
#include "vk_dlss.h"
#include "vk_draw.h"
#include "vk_gprof.h"   // ((Triforce, 12-03) the chain's parts timed by name: RX_VK_PASS_TIMING)
#include "vk_fsr3.h"   // (fsr3_wanted: AMD FSR 3.1 upscales with inputs of its own)
#include "vk_fg_blended.h"   // ((Triforce) fgbm_chain_keeps)
#include "vk_world_gate.h"   // ((Triforce) world_ui_piece_drawn)
#include "vk_fsr3_inputs.h"   // ((Triforce, FSR3-03) its inputs' Frame and scene sizes: temporal_fsr3_motion)
#include "vk_fsr3fi.h"   // ((Triforce) frames_wanted: AMD FSR 3.1's frame interpolation asked, temporal_fg_motion)
#include "vk_framegen.h"   // ((Triforce) 12-02: framegen_ngx_makes)
#include "vk_fsr4.h"
#include "vk_xess.h"     // ((Triforce) Intel XeSS, the chain's third engine)
#include "xess_rules.h"  // (RX_VK_XESS as it is read)
#include "vk_menu.h"
#include "vk_renodx.h"   // (renodx_built: temporal_scene_format)
#include "vk_n64.h"      // ((Triforce, N64 Classic) its 3D pass takes the gameplay upscale while it is on: temporal_mode)
#include "vk_texture.h"
#include "vk_xr.h"   // (Triforce VR: the scene's camera and depth for the headset)

#include "shaders/dlss_actor_frag_spv.h"
#include "shaders/dlss_capture_vert_spv.h"
#include "shaders/dlss_actor_vert_spv.h"
#include "shaders/dlss_merge_comp_spv.h"
#include "shaders/dlss_out_comp_spv.h"
#include "shaders/dlss_out_hdr_comp_spv.h"
#include "shaders/dlss_prep_hdr_comp_spv.h"
#include "shaders/dlss_prep_comp_spv.h"
#include "reshade/fx_runtime.h"   // ((Triforce) reshade::depth_requested: the scene's depth for a ReShade preset that reads it)
#include "vk_work.h"   // (after the others: counts the commands that do GPU work, for full_barrier)

namespace mkwvk {

namespace ur = upscaler_rows;
bool present_held_last();   // ((Triforce) vk_replay.cpp: the last present held its frame, the hold of the last picture)

namespace {
int env_switch(const char* name) {   // (-1: unset)
    const char* e = getenv(name);
    return e && *e ? atoi(e) : -1;
}
}  // namespace

namespace {
int env_dlss() { static const int v = env_switch("RX_VK_DLSS"); return v; }   // (read at the first ask, as the others)
int env_fsr4() { static const int v = env_switch("RX_VK_FSR4"); return v; }
int env_xess() { static const int v = xess_rules::env_mode(getenv("RX_VK_XESS")); return v; }   // ((Triforce) Intel XeSS)
/// ((Triforce) An engine of this chain: DLSS / DLAA, FSR 4 / its native AA, Intel XeSS / its Native AA
bool chain_engine(int v) { return ur::is_dlss(v) || ur::is_fsr4(v) || ur::is_xess(v); }
/// Whether the chosen engine runs here (its library's answer)
bool engine_runs(int v) {
    return (!ur::is_dlss(v) || dlss_why() == DLSS_OK) && (!ur::is_fsr4(v) || fsr4_why() == FSR_OK) &&
           (!ur::is_xess(v) || xess_why() == XESS_OK);
}
bool stood_in(int mode);          // ((Triforce, FSR4-1) below: the engine off after failures, the game's upscale in its place)
void rearm_on_choice(int choice);  // (and a fresh choice on the Upscaler row trying it anew)
}  // namespace

bool temporal_env_chosen() {
    // (only where the engine asked for runs: else a saved FSR 3.1 stays, not the game's own. DLSS before FSR 4 before XeSS,
    // as below)
    if (env_dlss() > 0) return dlss_why() == DLSS_OK;
    if (env_fsr4() > 0) return fsr4_why() == FSR_OK;
    return env_xess() > 0 && xess_why() == XESS_OK;
}

int temporal_mode_of(int choice, bool now) {
    const int dlss = env_dlss(), fsr4 = env_fsr4(), xess = env_xess();
    int v = choice;
    if (dlss > 0) v = dlss >= 2 ? ur::DLAA : ur::DLSS;   // (2 and up: DLAA, as RX_VK_DLSS was clamped before)
    else if (fsr4 > 0) v = fsr4 >= 2 ? ur::FSR4_AA : ur::FSR4;
    else if (xess > 0) v = xess >= 2 ? ur::XESS_AA : ur::XESS;
    // ((Triforce, 11-22, N64 Classic) while its 3D pass draws the gameplay upscale, the game's own as far as the chain is
    // concerned (n64_rules.h upscaler): no jitter, no motion, no feature drawn. The row and the switches keep their values
    if (now) v = n64_rules::upscaler(n64_in_front(), v);
    // (FSR 3.1, the row's 3, is not an engine of this chain: the game's own as far as it is concerned. Nor anything while
    // FSR 3.1 upscales: one upscaler at a time, and one camera jitter. A switch above goes over the row's FSR 3.1 too
    // (fsr3_wanted asks temporal_env_chosen); RX_VK_FSR=1 goes over them)
    if (!chain_engine(v)) return ur::GAME;
    if (fsr3_wanted_of(choice, now)) return ur::GAME;
    if (ur::is_dlss(v) && dlss_why() != DLSS_OK) return ur::GAME;
    if (ur::is_fsr4(v) && fsr4_why() != FSR_OK) return ur::GAME;
    if (ur::is_xess(v) && xess_why() != XESS_OK) return ur::GAME;   // ((Triforce) Intel XeSS)
    // ((Triforce, FSR4-1) off after failing again and again: the game's own, which the Upscaler row and the rows after it
    // then say. Not while it waits to try again: the hooks that feed the chain stay on for the retry)
    if (now && stood_in(v)) return ur::GAME;
    return v;
}

int temporal_mode() {
    // ((Triforce, 11-26) the row as applied, not as it is being stepped: vk_menu.h applied_dlss)
    const int v = applied_dlss();
    rearm_on_choice(v);
    return temporal_mode_of(v, true);
}

int temporal_stood_in() {
    const int dlss = env_dlss(), fsr4 = env_fsr4(), xess = env_xess();
    int v = applied_dlss();   // ((Triforce, 11-26) as applied)
    if (dlss > 0) v = dlss >= 2 ? ur::DLAA : ur::DLSS;
    else if (fsr4 > 0) v = fsr4 >= 2 ? ur::FSR4_AA : ur::FSR4;
    else if (xess > 0) v = xess >= 2 ? ur::XESS_AA : ur::XESS;
    if (!chain_engine(v) || fsr3_wanted()) return ur::GAME;
    if (!engine_runs(v)) return ur::GAME;
    return stood_in(v) ? v : ur::GAME;
}
bool temporal_wanted() { return temporal_mode() != ur::GAME; }
namespace {
bool pre_wanted(int mode);   // (below: the engine, or AMD FSR 3.1, before the game's bloom and tone mapping)
}
// (AMD FSR 3.1's Native AA too, which is not an engine of this chain: vk_fsr3.cpp fsr3_native)
bool temporal_full_scale() { return ur::full_scale(temporal_mode()) || fsr3_native(); }
bool temporal_before_bloom() { return pre_wanted(temporal_mode()); }

float temporal_sharpness() {
    static const bool off = [] {
        const char* e = getenv("RX_VK_SHARPEN_3D");
        return e && *e && atoi(e) == 0;
    }();
    return off ? 0.0f : sharpen_rules::amount(opts.sharpness);
}
namespace {
// ((Triforce) whether the chain's last colour was RenoDX's RGBA16F scene (linear HDR): -1 before its first frame, when the
// run's scene format answers. The chain sets it each frame; temporal_sharpens_3d reads it on the present's thread)
std::atomic<int> chain_rgba16f{-1};
bool chain_hdr_scene() {
    const int v = chain_rgba16f.load(std::memory_order_relaxed);
    return v < 0 ? temporal_scene_format(VK_FORMAT_R16G16B16A16_SFLOAT) : v != 0;
}
}  // namespace
bool temporal_sharpens_3d() {
    if (temporal_sharpness() <= 0.0f) return false;
    if (fsr3_wanted()) return fsr3::sharpens();
    const int mode = temporal_mode();
    if (ur::is_fsr4(mode)) return true;      // (FSR 4's own, in its dispatch: vk_fsr4.cpp)
    // (AMD's RCAS over DLSS's picture, in the chain below: ((Triforce) the tone mapped picture alone, sharpen_rules.h
    // lone_rcas; over linear HDR light the window pass sharpens. Intel XeSS's too: it has no sharpening of its own)
    if (ur::is_dlss(mode) || ur::is_xess(mode)) return fsr3::rcas_ok() && sharpen_rules::lone_rcas(pre_wanted(mode), chain_hdr_scene());
    return false;
}

namespace {

struct Image {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation memory = nullptr;
    VkImageView view = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t width = 0, height = 0;
    TemporalImage shown() const { return {image, view, format, width, height}; }
};

struct Camera {
    float current[16]{};      // (its view-projection)
    float view[12]{}, proj[16]{};   // (its view, 3 x 4, and projection apart: the buffer's 0x00 and 0x70, row major)
    float jitter[2]{};        // (the projection's offset of the picture's centre, in clip space: nx2/oot_jitter.py)
    float near_z = 0, far_z = 0, fov_y = 0;   // (its projection's, 0 when it is not a plain perspective one)
    uint32_t width = 0, height = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;   // (the scene's colour target's: for the log)
    const Texture* color = nullptr;          // (the scene's colour target itself: temporal_pre_tonemap draws into it)
    Texture* depth = nullptr;
    // (the two textures' creation numbers and texture_destroyed_count when taken: one destroyed since is not used. It was
    // texture_destroy_generation, which any texture's end changes: there_still)
    uint32_t color_id = 0, depth_id = 0;
    uint64_t noted = 0;
    uint64_t frame = 0;       // (texture_frame_no when taken)
    bool valid = false;
};

/// ((Triforce) A ReShade preset's DEPTH input (reshade/fx_runtime.cpp): the scene's depth target as the camera's draw named it,
/// kept apart from the camera above, which the upscale takes each frame before the preset runs, and kept with the Upscaler at
/// the game's own too (temporal_note_scene_draw). Its creation number and texture_destroyed_count when taken: there_still)
struct ReshadeDepth {
    Texture* texture = nullptr;
    uint32_t width = 0, height = 0, id = 0;
    uint64_t noted = 0, frame = 0;
};

/// An engine as the chain keeps it: started once, failed for good once (not there, or its shaders not made)
struct Engine {
    const TemporalEngine* e = nullptr;
    bool started = false, ok = false;
    std::atomic<bool> failed{false};   // (atomic: temporal_jitter_size reads it on the game's thread, without the lock)
    // ((Triforce, FSR4-1) what it made not made, or its evaluation failed: tried again 2 s later, off after four in a row
    // until the Upscaler row is set again (temporal_rules.h Retry; fail_again, rearm_on_choice)
    temporal_rules::Retry retry;
};
int64_t now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// (begin_redraw takes a slot of the cameras' ring each time: the skinned redraw, the scene's, and at the present the UI pieces' and
// the blended draws', at most four a frame. The ring covers three frames of them, one more than the two that can be in flight, so
// a slot the GPU may still read is not written again)
constexpr int kUploadsPerFrame = 4, kUploadFrames = 3;

struct State {
    std::mutex mu;
    Engine engines[3];               // (DLSS, FSR 4, (Triforce) Intel XeSS: engine_of)
    const TemporalEngine* drawing = nullptr;   // (the engine that drew last: another one starts a new history)
    Image color, depth, motion, output;
    Image sharp;   // ((Triforce, S1) DLSS's picture through AMD's RCAS: the Sharpness row before the HUD
    // (the engine before the bloom, scaling up: the scene's colour target as its pass left it, in the scene's format; and
    // the engine's picture with what the game drew into the scene since: shaders/dlss_merge.comp)
    Image base, merged;
    VkDescriptorSetLayout merge_set = VK_NULL_HANDLE;
    VkPipelineLayout merge_layout = VK_NULL_HANDLE;
    VkPipeline merge = VK_NULL_HANDLE;
    bool pre_touched = false;   // (a draw into the scene since the engine's pass, this frame)
    // (the picture drawn before the bloom this frame, linear HDR: an engine's (output), or AMD FSR 3.1's own)
    struct {
        VkImageView view = VK_NULL_HANDLE;
        uint32_t width = 0, height = 0;
    } pre_picture;
    VkDescriptorSetLayout prep_set = VK_NULL_HANDLE, out_set = VK_NULL_HANDLE;
    VkPipelineLayout prep_layout = VK_NULL_HANDLE, out_layout = VK_NULL_HANDLE;
    // (local, RenoDX port) the same passes for an RGBA16F scene (the shaders' -DHDR): linear HDR colour in and out. The
    // plain ones' layouts; made at the first HDR frame
    VkPipeline prep_hdr = VK_NULL_HANDLE, out_hdr = VK_NULL_HANDLE;
    VkPipeline prep = VK_NULL_HANDLE, out = VK_NULL_HANDLE;
    VkSampler point = VK_NULL_HANDLE, linear = VK_NULL_HANDLE;
    Camera cam;               // (this frame's, since the last upscale)
    // (the engine before the game's bloom and tone mapping, temporal_pre_point: the program of the first draw after the
    // scene's last, as the frame before had it (the bloom's first pass); this frame's so far; whether the engine drew there
    // this frame, the upscale's dispatch still to come; the scene it drew into; draws into the scene after it)
    // (a draw as the point is known by: its program and its colour target 0's format and size. The pause screen draws the
    // bloom's program too, into other targets, in frames that have no upscale: not the point)
    struct PrePoint {
        uint64_t program = 0;
        VkFormat format = VK_FORMAT_UNDEFINED;
        uint32_t width = 0, height = 0;
        bool operator==(const PrePoint& o) const {
            return program == o.program && format == o.format && width == o.width && height == o.height;
        }
    };
    PrePoint pre_key, pre_candidate;
    // ((Triforce, 12-04) atomic: temporal_pre_composite reads it first without the lock, at every single-target draw (the
    // parallel replay's helper threads all took the one lock there to read false); written only with mu held)
    std::atomic<bool> pre_pending{false};
    uint64_t pre_frame = 0;   // (the frame the engine drew there: pending from an earlier frame had no upscale after it)
    // (after it, the game's tone mapping draw (temporal_pre_composite): the target it draws into, the picture before the
    // game's own edge anti-aliasing; whether it was drawn again into the upscale's output at the output's size, from the
    // engine's picture (an engine that scales up); that output as the upscale's dispatch last had it)
    const Texture* pre_final = nullptr;
    bool pre_direct = false;
    Texture* pre_out = nullptr;
    uint32_t pre_out_id = 0;   // (its creation number and texture_destroyed_count when noted: there_still)
    uint64_t pre_out_noted = 0;
    const Texture* pre_scene = nullptr;
    uint32_t pre_scene_id = 0;   // (its creation number and texture_destroyed_count when drawn into: pre_scene_alive)
    uint64_t pre_scene_noted = 0;
    uint64_t pre_late = 0, pre_drawn = 0, pre_missed = 0;
    int pre_miss_run = 0;   // (frames in a row without the point)
    uint64_t pre_late_frame = 0;
    int pre_late_dumps = 0;
    // (the gameplay upscale's output, as last seen: the scene sizes the upscaler can take follow from it,
    // temporal_scene_size. Read on the game's draws without the lock)
    std::atomic<uint32_t> out_w{0}, out_h{0};
    ReshadeDepth reshade_depth;   // ((Triforce) a ReShade preset's depth, this frame's scene's)
    std::atomic<uint32_t> reshade_w{0}, reshade_h{0};   // ((Triforce) the picture the preset runs on: the scene sizes it takes)
    std::atomic<uint64_t> last_frame{0};   // (the frame an engine last drew: read on the game's thread too)
    float last_jitter[2]{};   // (its camera's jitter: the frame before's, for the next one)
    float last_vp[16]{};      // (its camera's view-projection: the frame before's)
    // ((Triforce) camera cuts: the pose of the camera the engine was last given (framegen_rows.h pose_of), when, and how many)
    framegen_rows::Pose last_pose;
    std::chrono::steady_clock::time_point last_pose_time{};
    bool have_pose = false;
    uint64_t cuts = 0;
    // ((Triforce) the scene's size while an engine draws, the host's jitter's scale, and its sequence's length for the engine's
    // scale (dlss_jitter_phases): one sample, whole (temporal_jitter.h)
    TemporalJitter jitter;
    std::unordered_map<VkImage, VkImageView> depth_views;
    uint64_t depth_views_gen = 0;
    const char* reason = nullptr;
    int reason_repeats = 0;
    const TemporalEngine* told_first = nullptr;
    bool told_camera = false;
    bool told_sharp = false;   // ((Triforce, S1) the first picture sharpened before the HUD was said)
    bool told_sharp_hdr = false;   // ((Triforce) and that a linear HDR picture is left to the window pass (lone_rcas))
    // (actor motion: the skinned draws into the scene since the last upscale; the poses the engine last drew, by draw: the
    // frame before's, where they were copied to in one of the two pose buffers (each frame's poses go to the other one))
    struct Skin {
        SkinnedDraw k;
        uint64_t key = 0;
        uint32_t nbones = 0;
        // (its pose as the draw had it, read when it was recorded: the origin (12 bytes, 4 more), then the bones. Empty: not
        // readable, copied on the GPU at the upscale instead)
        std::vector<uint8_t> pose;
    };
    std::vector<Skin> skins;
    struct Pose {
        uint32_t at = 0, nbones = 0;   // (bytes into its buffer: the origin, then the bones from at + 16)
        uint64_t frame = 0;
        int buf = 0;                   // (which of pose_buffers)
        bool placed = false;           // ((Triforce) read at the draw: its place is known, and the next frame pairs by it)
        float place[3]{};              // (dlss_actor::place_of)
    };
    // ((Triforce) copies of one model paired by place, pair_copies: when the frame before's were taken, for the reach; and
    // the stored draws' frame before's copies with a place, by key)
    std::chrono::steady_clock::time_point pairs_time{};
    struct PlacedBefore {
        uint64_t key = 0;
        float place[3]{};
    };
    std::vector<PlacedBefore> placed_before;
    std::unordered_map<uint64_t, Pose> poses;
    FlatMap<uint64_t, uint32_t> model_bones;   // (by model: the bones its vertices use, 0 when unreadable; flat, 12-03)
    struct PoseBuffer {
        VkBuffer buffer = VK_NULL_HANDLE;
        VmaAllocation memory = nullptr;
        uint64_t address = 0;
        uint8_t* map = nullptr;
    } pose_buffers[6];          // (a ring, written by the CPU: one a frame, read that frame and the next, then left for frames
                                // still in flight, as uploads)
    int pose_at = 0;            // (this frame's)
    VkPipelineLayout actor_layout = VK_NULL_HANDLE;   // (the redraws': the bones' and the stored positions')
    VkPipeline actor = VK_NULL_HANDLE, capture = VK_NULL_HANDLE;
    VkPipeline capture_depth = VK_NULL_HANDLE;   // ((Triforce) capture's, with the frame generator's depth too)
    bool actor_tried = false, capture_tried = false, layout_tried = false, capture_depth_tried = false;
    // (capture motion: the draws that stored their positions since the last upscale, where (temporal_capture_draw); the
    // frame before's, by draw (dlss_actor::key), from the upscale at captured_frame; the buffers they are in, a ring, each a
    // frame's: written by the scene's draws, read at that frame's upscale and the next one's, then left for frames in flight)
    struct Captured {
        CaptureDraw k;
        uint64_t key = 0;
        uint64_t address = 0;
        uint32_t first = 0, count = 0;
        float jitter[2]{};      // (its own camera's, when own: dlss_actor::camera_jitter; else the scene's is used)
        bool own = false;
        bool placed = false;    // ((Triforce) a skinned draw's place, read at its draw (note_skinned_place): pair_copies)
        float place[3]{};
        bool origin_ok = false; // ((Triforce) not skinned: its object's origin as read at the draw, its place if its model has copies)
        float origin[3]{};
        uint64_t frame = 0;     // ((Triforce) texture_frame_no when it was recorded: a UI piece is drawn in its own frame only)
        bool used = false;      // ((Triforce) a UI piece ui_motion drew already (or refused): never again, never counted late)
    };
    // (the camera read last for a stored draw, most draws of a frame having the same one)
    uint64_t capture_camera = 0, capture_camera_view = 0;
    float capture_camera_jitter[2]{};
    bool capture_camera_own = false;
    uint64_t capture_unjittered = 0;   // (stored draws whose own camera's jitter is not the scene's, since the last status line)
    std::vector<Captured> captured;
    // ((Triforce) the tagged UI pieces among them (Captured::frame: the frame they were recorded in) stay in
    // captured past take_captures (a bubble is recorded in the HUD stage, after the upscale's take), and ui_motion takes them at
    // the present of their own frame; the frame before's are ui_before (by key, of the frame ui_frame). ui_refused: pieces it left
    // out for another frame's stamp
    std::unordered_map<uint64_t, Captured> ui_before;
    uint64_t ui_frame = 0, ui_refused = 0, blended_refused = 0;
    // ((Triforce) the blended draws' (CaptureDraw::blended) frame before, as ui_before, of the same frame ui_frame, apart so a
    // bubble and a blended draw never pair; blended_log_at: the last log line (RX_VK_FG_BLENDED_MOTION_LOG))
    std::unordered_map<uint64_t, Captured> blended_before;
    std::chrono::steady_clock::time_point blended_log_at{};
    // ((Triforce, 11-21, the upscaler audit's UPS-02) both keep their memory from frame to frame (capture_tables.h): as
    // std::unordered_map they took a node from the heap for every stored draw every frame, and gave it back the frame after.
    // RX_VK_CAPTURE_TABLES=0: as before
    const bool capture_tables_kept = capture_tables::kept(getenv("RX_VK_CAPTURE_TABLES"));
    capture_tables::Nth captured_models{capture_tables_kept};   // (by model: its draws so far this frame, for the key's nth)
    capture_tables::Nth blended_models{capture_tables_kept};    // (the same for the blended draws: they never shift the scene's nth)
    capture_tables::Before<Captured> captured_before{capture_tables_kept};
    // ((Triforce) the models drawn 2+ times this frame and the frame before (copies: their object's origin is read at the draw),
    // and where in `captured` each model's first draw is (read once its second shows up))
    // ((Triforce, 12-03) flat (flat_map.h), their arrays kept from frame to frame: as std::unordered_set/_map each stored draw
    // took a node from the heap every frame, given back at the frame's end)
    FlatMap<uint64_t, char> multi_now, multi_before;
    FlatMap<uint64_t, size_t> capture_first;
    uint64_t captured_frame = 0;
    struct CaptureBuffer {
        VkBuffer buffer = VK_NULL_HANDLE;
        VmaAllocation memory = nullptr;
        uint64_t address = 0, size = 0;
    } capture_buffers[4];
    int capture_at = 0;                // (this frame's)
    uint64_t capture_used = 0;         // (bytes of it given out)
    uint64_t capture_frame = 0;        // (the frame its first draw was recorded in: stale once that is over a frame ago)
    uint64_t capture_want = 0;         // (the size the next ones are made at: grown when a frame ran out)
    bool capture_full = false;         // (this frame's ran out: a draw was given no slot)
    int capture_ok = -1;               // (buffer device addresses and 64-bit integers in shaders: -1 not asked yet)
    // (by index buffer, count and type: the least and greatest index, read once (dlss_actor::index_range); unreadable: none)
    struct IndexRange { uint32_t lo = 0, hi = 0; bool ok = false; };
    // ((Triforce, 12-03) open addressing (flat_map.h): as std::unordered_map its lookup, on every stored draw, was 87% of
    // temporal_capture_draw's own time (a prime division and a node pointer followed, a cache miss each))
    FlatMap<uint64_t, IndexRange> index_ranges;
    uint64_t capture_slots = 0, capture_draws = 0, capture_bytes_peak = 0;   // (since the last status line)
    // (a diagnostic, RX_VK_DLSS_PROBE=1: the first positions of the frame's largest stored draw, this frame's and the frame
    // before's, copied back and compared a few frames later with the camera's motion of the same vertices, in the log)
    struct Probe {
        VkBuffer buffer = VK_NULL_HANDLE;
        VmaAllocation memory = nullptr;
        void* map = nullptr;
        uint64_t frame = 0, key = 0;
        uint32_t count = 0;
        float reproject[16]{}, jitter_now[2]{}, jitter_before[2]{}, size[2]{};
        bool used = false;
    } probes[8];
    int probe_at = 0, probes_told = 0;
    struct Upload {
        VkBuffer buffer = VK_NULL_HANDLE;
        VmaAllocation memory = nullptr;
        void* map = nullptr;
    } uploads[kUploadsPerFrame * kUploadFrames];   // (the cameras: a ring, one in use stays so for a few frames, as what later() frees)
    int upload_at = 0;
    uint64_t actor_draws = 0, actor_frames = 0, actor_skipped = 0;
    int64_t actor_ns = 0;       // (the CPU's time in it, since the last status line)
    uint64_t status_draws = 0, status_frames = 0;   // (actor_draws and _frames at the last status line: temporal_status)
    uint64_t status_drawn = 0, status_passed = 0;   // (since the last status line: frames an engine drew, and frames a network
                                                    // of the upscale's shape ran without it (its scene not this frame's))
    uint64_t engines_made = 0;  // (prepare's new histories: a feature or context made again, each a stall in play)
    float status_jitter[2]{};   // (the last evaluation's jitter, in render pixels, and whether it had motion)
    bool status_motion = false;
    // (value: vk_retirement_value when let go. The frames counted are the replay's: where nothing waits for the present ring
    // (no window, HOS_HEADLESS) only the recording ring bounds how far behind the GPU is, many frames when a frame has few
    // recordings, so 4 frames on did not prove the GPU done with it. Freed once both have passed; never at 0)
    struct Dead { uint64_t frame; uint64_t value; std::function<void()> free; };
    std::vector<Dead> dead;   // (what work in flight may still use: freed a few frames on)
    uint64_t asked = 0;       // (the frame an upscale last asked for an engine: temporal_idle)
    std::atomic<bool> holding{false};   // (an engine's state, images or frees still to do: temporal_idle has something to let go)
    std::atomic<bool> nr_freeing{false};   // ((Triforce) what DLSS 5 let go, still to free with the chain holding nothing else)
};
State& st() {
    // (never destroyed: Hookshot leaves through ExitProcess / exit() with the device alive, and `dead` may still hold an
    // engine's state then (an FSR context), whose destructor would call into a library already gone)
    static State& s = *new State;
    return s;
}

/// (Triforce, FSR4-1) The chain's slot of an Upscaler value's engine (DLSS and DLAA: 0; FSR 4: 1; (Triforce) Intel XeSS: 2)
int slot_index(int mode) { return ur::is_fsr4(mode) ? 1 : ur::is_xess(mode) ? 2 : 0; }
/// The same slot, without making its engine
Engine& slot_of(int mode) { return st().engines[slot_index(mode)]; }
/// Off after kFailMax failures in a row, or failed for good: the game's upscale stands in (temporal_mode says GAME)
bool stood_in(int mode) {
    const Engine& k = slot_of(mode);
    return k.retry.is_off() || k.failed.load(std::memory_order_relaxed);
}
/// A fresh choice on the Upscaler row (its applied value changed, vk_menu.h applied_dlss): an engine off after failures is
/// tried anew, with a count from 0
void rearm_on_choice(int choice) {
    static std::atomic<int> seen{-1};
    if (seen.load(std::memory_order_relaxed) == choice) return;
    const int was = seen.exchange(choice, std::memory_order_relaxed);
    if (was < 0 || was == choice) return;
    for (int i = 0; i < 3; i++)
        if (st().engines[i].retry.rearm())
            logf("vk: upscaler: the Upscaler row set again: %s tried anew", i == 2 ? "Intel XeSS" : i ? "AMD FSR 4" : "NVIDIA DLSS");
}

/// The gameplay upscale's output size, as it is seen: the scene sizes the upscaler can take (temporal_scene_size). Until the
/// first one, none: that frame keeps the game's upscale
void note_output(const Texture* out, uint32_t level) {
    State& s = st();
    s.out_w.store(std::max(1u, out->width >> level), std::memory_order_relaxed);
    s.out_h.store(std::max(1u, out->height >> level), std::memory_order_relaxed);
}

/// The chain's slot for the engine of an Upscaler value (DLSS and DLAA: DLSS's; FSR 4 and its native AA: FSR's; (Triforce)
/// Intel XeSS and its Native AA: XeSS's)
Engine& engine_of(int mode) {
    State& s = st();
    const int slot = slot_index(mode);
    Engine& k = s.engines[slot];
    if (!k.e) k.e = slot == 1 ? fsr4_engine() : slot == 2 ? xess_engine() : dlss_engine();
    return k;
}
const char* name_of(int mode) {
    switch (mode) {
    case ur::DLSS: return "NVIDIA DLSS";
    case ur::DLAA: return "NVIDIA DLAA";
    case ur::FSR4: return "AMD FSR 4";
    case ur::FSR4_AA: return "AMD FSR 4 Native AA";
    case ur::XESS: return "Intel XeSS";
    case ur::XESS_AA: return "Intel XeSS Native AA";
    default: return "the game's own";
    }
}

bool fail(const char* why) {   // (the network runs: why, when it changes and every 600th time)
    State& s = st();
    if (why != s.reason || ++s.reason_repeats % 600 == 0)
        logf("vk: %s: the game's upscale runs (%s)", name_of(temporal_mode()), why);
    if (why != s.reason) s.reason = why, s.reason_repeats = 0;
    return false;
}

void later(std::function<void()> f) { st().dead.push_back({texture_frame_no(), vk_retirement_value(), std::move(f)}); }
void drop_image(Image& im);

/// (Triforce, FSR4-1) The engine's creation or evaluation failed (why): what it made is let go, and the chain's images,
/// which the game's upscale does not use meanwhile, so the video memory it lacked (an area's textures loading) has come
/// back when it is tried again, kRetryNs later (the deferred frees run a few frames on). The kFailMax-th failure in a row
/// turns it off until the Upscaler row is set again (temporal_mode, rearm_on_choice). The game's upscale runs this frame
bool fail_again(Engine& k, const char* why) {
    State& s = st();
    k.e->release();
    if (s.drawing == k.e) s.drawing = nullptr;
    for (Image* im : {&s.color, &s.depth, &s.motion, &s.output, &s.sharp, &s.base, &s.merged}) drop_image(*im);
    s.pre_pending = false, s.pre_picture = {};
    s.last_frame = 0;   // (a new history when it draws again; no jitter meanwhile, temporal_jitter_size)
    if (k.retry.failed(now_ns()))
        logf("vk: %s: %s, %d times in a row: off, the game's upscale stands in until the Upscaler row is set again (frame %llu)",
             k.e->name, why, k.retry.count(), (unsigned long long)texture_frame_no());
    else
        logf("vk: %s: %s (%d of %d in a row): the game's upscale for 2 s while what it held is let go, then it is tried "
             "again (frame %llu)", k.e->name, why, k.retry.count(), temporal_rules::Retry::kFailMax,
             (unsigned long long)texture_frame_no());
    return fail(why);
}
/// Waiting to be tried again after a failure (fail_again)
bool waiting(const Engine& k) { return k.retry.waiting(now_ns()); }
void free_dead(bool all) {
    State& s = st();
    const uint64_t now = texture_frame_no(), done = vk_timeline_completed();
    for (size_t i = 0; i < s.dead.size();) {
        if (all || (now - s.dead[i].frame > 4 && s.dead[i].value && done >= s.dead[i].value)) {
            s.dead[i].free();
            s.dead[i] = std::move(s.dead.back());
            s.dead.pop_back();
        } else {
            i++;
        }
    }
}

void drop_image(Image& im) {
    if (!im.image) return;
    const Image old = im;
    later([old] {
        vkDestroyImageView(dev.device, old.view, nullptr);
        destroy_image(old.image, old.memory);
    });
    im = {};
}

bool make_image(VkCommandBuffer cmd, Image& im, VkFormat format, uint32_t w, uint32_t h, VkImageUsageFlags extra = 0) {
    if (im.image && im.format == format && im.width == w && im.height == h) return true;
    drop_image(im);
    VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ic.imageType = VK_IMAGE_TYPE_2D, ic.format = format, ic.extent = {w, h, 1}, ic.mipLevels = 1, ic.arrayLayers = 1;
    ic.samples = VK_SAMPLE_COUNT_1_BIT, ic.tiling = VK_IMAGE_TILING_OPTIMAL;
    ic.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | extra;
    if (!create_image(ic, im.image, im.memory)) return im = {}, false;
    VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vc.image = im.image, vc.viewType = VK_IMAGE_VIEW_TYPE_2D, vc.format = format;
    vc.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(dev.device, &vc, nullptr, &im.view) != VK_SUCCESS) {
        destroy_image(im.image, im.memory);
        return im = {}, false;
    }
    im.format = format, im.width = w, im.height = h;
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};   // (UNDEFINED -> GENERAL, once)
    b.srcStageMask = VK_PIPELINE_STAGE_2_NONE, b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = im.image, b.subresourceRange = vc.subresourceRange;
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.imageMemoryBarrierCount = 1, di.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &di);
    return true;
}

/// ((Triforce) The scene's colour before the frame's first selected draw (before) and after the run of them (after, copied where the
/// run ends, else when the captures are taken), for the blended redraws to keep to the pixels the draws painted. Its own lock: the
/// draws are recorded on several threads, and the chain's holds its own for a whole upscale
/// One frame's pair: the scene's colour before the selected draws and after them. A small ring of them, each kept for the frame whose
/// first selected draw copied it (the number Captured::frame carries: texture_frame_no when the draws were recorded), so a frame's
/// redraw at the present finds its own pair whichever frame has copied since. The images are made again only when the size changes
struct CoverSlot {
    Image before, after;
    Texture* scene = nullptr;
    uint32_t level = 0, layer = 0, width = 0, height = 0, id = 0;
    uint64_t noted = 0;                          // (texture_destroyed_count when the scene was noted: the texture gone since is not copied)
    uint64_t frame = ~0ull;                      // (the frame of this pair; ~0 while it holds none)
    bool has_before = false, has_after = false;
};
constexpr int kCoverRing = 3;
struct Cover {
    std::mutex mu;
    CoverSlot slot[kCoverRing];
    uint64_t frame = ~0ull;                      // (the frame whose first selected draw was claimed)
    uint64_t copies = 0;
    // (what the present's redraws found, since the log line last told: bound, or why not)
    uint64_t bound = 0, no_copy = 0, no_after = 0, late_take = 0, no_image = 0, last_inputs = ~0ull;
    // (the pictures after made at the end of a run of selected draws, and those made at the take for want of one)
    uint64_t afters = 0, afters_at_take = 0;
    // (set by a selected draw of the frame being recorded, cleared by the first draw into the same target that is not selected: that
    // draw's copy of the picture after is the run's end. Read without the lock by every draw, so atomic)
    std::atomic<bool> run_open{false};
    bool told = false;
};
Cover& cover_state() {
    static Cover c;
    return c;
}
/// The pair kept for a frame, or null
CoverSlot* cover_find(Cover& c, uint64_t frame) {
    for (CoverSlot& s : c.slot)
        if (s.frame == frame) return &s;
    return nullptr;
}
/// The pair for a frame's first selected draw: a free one, else the oldest frame's
CoverSlot* cover_claim(Cover& c, uint64_t frame) {
    CoverSlot* at = &c.slot[0];
    for (CoverSlot& s : c.slot) {
        if (s.frame == ~0ull) { at = &s; break; }
        if (s.frame < at->frame) at = &s;
    }
    at->frame = frame, at->has_before = at->has_after = false;
    return at;
}
/// Why the selected draws are redrawn whole, once
void cover_tell(Cover& c, const char* why) {
    if (c.told) return;
    c.told = true;
    logf("vk: blended cover: %s: the selected draws are redrawn whole", why);
}
/// The picture after the draws of the frame the captures taken now were recorded in (key: their Captured::frame): the scene's colour
/// as it is when the captures are taken (the chain has not written to it yet), once, and only for a frame whose before picture was made
/// and only in that frame (a take in a later one finds the target drawn into again). Outside a pass
bool cover_copy_after(VkCommandBuffer cmd, Cover& c, CoverSlot* s) {
    if (texture_destroyed_since(s->id, s->noted)) return false;
    if (!make_image(cmd, s->after, s->before.format, s->width, s->height, VK_IMAGE_USAGE_TRANSFER_DST_BIT)) return cover_tell(c, "its picture after was not made"), false;
    full_barrier(cmd);   // (the draws into the target, and the picture before's copy)
    VkImageCopy r{};
    r.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, s->level, s->layer, 1};
    r.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    r.extent = {s->width, s->height, 1};
    vkCmdCopyImage(cmd, s->scene->image, VK_IMAGE_LAYOUT_GENERAL, s->after.image, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    full_barrier(cmd);   // (the copy, before the present's redraws sample it)
    s->has_after = true;
    return true;
}
/// The fallback: only for a frame whose run of selected draws made no copy of its own (nothing was drawn into the target after them
/// that the renderer told apart, or they were recorded where it could not)
void cover_after(VkCommandBuffer cmd, uint64_t key) {
    if (key == ~0ull) return;
    Cover& c = cover_state();
    std::lock_guard lk(c.mu);
    CoverSlot* s = cover_find(c, key);
    if (!s || !s->has_before || s->has_after || !s->scene) return;
    if (key != texture_frame_no()) return (void)++c.late_take;
    if (cover_copy_after(cmd, c, s)) ++c.afters_at_take;
}
/// What the present's redraws found since the last call, as text for the log line (and counted again from zero)
std::string cover_found() {
    Cover& c = cover_state();
    std::lock_guard lk(c.mu);
    std::string o = " (bound " + std::to_string((unsigned long long)c.bound) + ", not: no copy of the inputs' frame " +
                    std::to_string((unsigned long long)c.no_copy) + ", copy but no after " + std::to_string((unsigned long long)c.no_after) +
                    ", after skipped in a later frame " + std::to_string((unsigned long long)c.late_take) + ", images missing " +
                    std::to_string((unsigned long long)c.no_image) + "; afters " + std::to_string((unsigned long long)c.afters) +
                    ", afters at take " + std::to_string((unsigned long long)c.afters_at_take) + "; last inputs' frame " + std::to_string((long long)c.last_inputs) +
                    ", frames held";
    for (const CoverSlot& s : c.slot) o += " " + std::to_string((long long)s.frame);
    o += ")";
    c.bound = c.no_copy = c.no_after = c.late_take = c.no_image = c.afters = c.afters_at_take = 0;
    return o;
}

/// One compute pipeline of a layout; pipe stays null when it fails
bool make_compute(const uint32_t* code, size_t size, VkPipelineLayout layout, VkPipeline& pipe) {
    VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    mi.codeSize = size, mi.pCode = code;
    VkShaderModule m{};
    if (vkCreateShaderModule(dev.device, &mi, nullptr, &m) != VK_SUCCESS) return false;
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, m, "main", nullptr};
    ci.layout = layout;
    const bool ok = vkCreateComputePipelines(dev.device, VK_NULL_HANDLE, 1, &ci, nullptr, &pipe) == VK_SUCCESS;
    vkDestroyShaderModule(dev.device, m, nullptr);
    if (!ok) pipe = VK_NULL_HANDLE;
    return ok;
}

/// One compute pipeline with push descriptors; what it made is destroyed again when a step fails
bool make_pipeline(const uint32_t* code, size_t size, const VkDescriptorType* types, uint32_t n, uint32_t push,
                   VkDescriptorSetLayout& set, VkPipelineLayout& layout, VkPipeline& pipe) {
    const auto undo = [&] {
        if (layout) vkDestroyPipelineLayout(dev.device, layout, nullptr);
        if (set) vkDestroyDescriptorSetLayout(dev.device, set, nullptr);
        set = VK_NULL_HANDLE, layout = VK_NULL_HANDLE, pipe = VK_NULL_HANDLE;
        return false;
    };
    VkDescriptorSetLayoutBinding b[8]{};
    for (uint32_t i = 0; i < n; i++) b[i] = {i, types[i], 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
    li.bindingCount = n, li.pBindings = b;
    if (vkCreateDescriptorSetLayout(dev.device, &li, nullptr, &set) != VK_SUCCESS) return set = VK_NULL_HANDLE, undo();
    const VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, push};
    VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pi.setLayoutCount = 1, pi.pSetLayouts = &set, pi.pushConstantRangeCount = 1, pi.pPushConstantRanges = &pr;
    if (vkCreatePipelineLayout(dev.device, &pi, nullptr, &layout) != VK_SUCCESS) return layout = VK_NULL_HANDLE, undo();
    return make_compute(code, size, layout, pipe) || undo();
}

/// The two passes' pipelines and the samplers, once (temporal_upscale stops trying when this fails). hdr: their HDR
/// variants too, which an RGBA16F scene draws with
bool make_pipelines(bool hdr) {
    State& s = st();
    if (s.prep && s.out && s.point && s.linear && (!hdr || (s.prep_hdr && s.out_hdr))) return true;
    if (!dev.push_descriptor || !vkCmdPushDescriptorSetKHR) return false;
    const VkDescriptorType S = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, I = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    const VkDescriptorType prep_types[5] = {S, S, I, I, I}, out_types[2] = {S, I};
    if (!s.prep && !make_pipeline(DLSS_PREP_COMP_SPV, sizeof DLSS_PREP_COMP_SPV, prep_types, 5, 84, s.prep_set, s.prep_layout, s.prep))
        return false;
    if (!s.out && !make_pipeline(DLSS_OUT_COMP_SPV, sizeof DLSS_OUT_COMP_SPV, out_types, 2, 12, s.out_set, s.out_layout, s.out))
        return false;
    if (hdr && !s.prep_hdr && !make_compute(DLSS_PREP_HDR_COMP_SPV, sizeof DLSS_PREP_HDR_COMP_SPV, s.prep_layout, s.prep_hdr))
        return false;
    if (hdr && !s.out_hdr && !make_compute(DLSS_OUT_HDR_COMP_SPV, sizeof DLSS_OUT_HDR_COMP_SPV, s.out_layout, s.out_hdr))
        return false;
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = si.minFilter = VK_FILTER_NEAREST;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (!s.point && vkCreateSampler(dev.device, &si, nullptr, &s.point) != VK_SUCCESS) return s.point = VK_NULL_HANDLE, false;
    si.magFilter = si.minFilter = VK_FILTER_LINEAR;
    if (!s.linear && vkCreateSampler(dev.device, &si, nullptr, &s.linear) != VK_SUCCESS) return s.linear = VK_NULL_HANDLE, false;
    return true;
}

/// A texture kept from an earlier draw is the same one still: it was not destroyed since it was noted (its creation number
/// and texture_destroyed_count then). texture_destroy_generation was asked before, which any texture's end changes: on a
/// card whose video memory is full the cache lets textures go in most frames, and each of those frames lost the engine
/// or its picture at the output's size
bool there_still(uint32_t id, uint64_t noted) { return !texture_destroyed_since(id, noted); }
bool there_still(const Camera& cam) { return there_still(cam.color_id, cam.noted) && there_still(cam.depth_id, cam.noted); }
/// The scene's target the engine drew into before the bloom, unless that texture went since: then the pending point is
/// dropped. (0.7.0 crash at pre_dispatch: the stale pointer read after the scene's target went with a window resize, an
/// alt-tab or an area change while a point was still pending; RX_VK_PRE_SCENE_CHECK=0 = as before)
bool pre_scene_alive(State& s) {
    static const bool check = !getenv("RX_VK_PRE_SCENE_CHECK") || strcmp(getenv("RX_VK_PRE_SCENE_CHECK"), "0");
    if (!s.pre_scene) return false;
    if (!check || there_still(s.pre_scene_id, s.pre_scene_noted)) return true;
    s.pre_scene = nullptr, s.pre_pending = false, s.pre_final = nullptr, s.pre_direct = false;
    return false;
}

/// A view of a depth texture's depth alone, for sampling (made once per image); of a colour texture, its colour (the
/// scene's target, sampled and written by temporal_pre_tonemap)
VkImageView depth_view(Texture* t) {
    State& s = st();
    const uint64_t gen = texture_destroy_generation();
    if (gen != s.depth_views_gen) {   // (a texture was destroyed: its image's view may be stale)
        auto old = std::move(s.depth_views);
        s.depth_views.clear();
        later([old] {
            for (const auto& [image, view] : old) vkDestroyImageView(dev.device, view, nullptr);
        });
        s.depth_views_gen = gen;
    }
    if (auto it = s.depth_views.find(t->image); it != s.depth_views.end()) return it->second;
    VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vc.image = t->image, vc.viewType = VK_IMAGE_VIEW_TYPE_2D, vc.format = t->format;
    vc.subresourceRange = {(t->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT,
                           0, 1, 0, 1};
    VkImageView v = VK_NULL_HANDLE;
    if (vkCreateImageView(dev.device, &vc, nullptr, &v) != VK_SUCCESS) v = VK_NULL_HANDLE;
    s.depth_views[t->image] = v;
    return v;
}

// ---- actor motion: the skinned draws drawn again into the motion, each pixel they show moved by its own bones ----

/// RX_VK_DLSS_ACTORS: what gives what moves by itself its own motion. 0: nothing (the camera's motion alone); bones (or 2):
/// the skinned draws from their bones (actor_motion), as before; else (unset, 1) every draw from the positions its vertex
/// stage stored (capture_motion), or the bones when the stages store none (RX_VK_DLSS_CAPTURE=0, vk_shader.cpp)
enum MotionMode { kMotionCamera = 0, kMotionCapture = 1, kMotionBones = 2 };
std::atomic<uint64_t> bench_upscales{0};   // (the upscales an engine drew: RX_VK_DLSS_BENCH's clock)
constexpr uint64_t kBenchFrames = 300;     // (a mode's turn)
MotionMode motion_mode() {
    // (RX_VK_DLSS_BENCH=1, a measurement: the three take turns of kBenchFrames upscales each, the camera's motion alone, the
    // bones, the stored positions, and each turn's frame time is logged: temporal_upscale)
    static const bool bench = env_switch("RX_VK_DLSS_BENCH") > 0;
    if (bench) {
        static const MotionMode turns[3] = {kMotionCamera, kMotionBones, kMotionCapture};
        return turns[(bench_upscales.load(std::memory_order_relaxed) / kBenchFrames) % 3];
    }
    static const MotionMode m = [] {
        const char* e = getenv("RX_VK_DLSS_ACTORS");
        const char* c = getenv("RX_VK_DLSS_CAPTURE");
        const bool stored = !c || atoi(c) != 0;
        if (e && (!strcmp(e, "bones") || !strcmp(e, "2"))) return kMotionBones;
        if (e && *e && atoi(e) == 0) return kMotionCamera;
        return stored ? kMotionCapture : kMotionBones;
    }();
    return m;
}

using ActorPush = dlss_actor::Push;

/// ((Triforce) the chain's barriers between its own passes (draw_engine): a full barrier (full_barrier), or with
/// RX_VK_TEMPORAL_NARROW=1 one that waits only for the stages and writes of the pass before (src), for everything after.
/// The barrier before the chain (the scene's draws, and an event's write held for it) and the one after the engine's
/// evaluation (its library's own work) stay full either way. Off by default: a speed change measured elsewhere (mostly in
/// an FSR 3.1 path Triforce does not have), not here
void chain_barrier(VkCommandBuffer cmd, VkPipelineStageFlags2 src, VkAccessFlags2 src_access) {
    static const bool narrow = env_switch("RX_VK_TEMPORAL_NARROW") > 0;
    if (!narrow) return full_barrier(cmd);
    VkMemoryBarrier2 b{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    b.srcStageMask = src, b.srcAccessMask = src_access;
    b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.memoryBarrierCount = 1, di.pMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &di);
}
// ---- (Triforce) copies of one model paired by place, not by draw order ----
// The game draws some models more than once a frame (the four Gossip Stones by the Temple of Time: one skinned model drawn
// four times, by two models, in another order from frame to frame), and a draw was paired with the frame before's by its
// n-th draw of its model (dlss_actor::key): a stone took its neighbour's pose (or stored positions) as its own frame
// before, and its motion pointed at the neighbour: frame generation drew a stone part way to the next one, doubled or
// smeared. A skinned draw's place (its origin plus its bones' mean translation, read as the draw was submitted) now pairs
// the copies of its model (dlss_actor::pair_by_place), for both motion sources: the bones (actor_motion) and the stored
// positions (capture_motion, the default), whose skinned draws have their place read at the draw for it
// (note_skinned_place). A draw without a place (not skinned, or not readable) pairs by its n-th as before, unless that one
// of the frame before is already another's by place. A copy of a model that had copies with a place the frame before, and
// none within the reach, gets the camera's motion for that frame.
// RX_VK_DLSS_ACTOR_PLACE=0: by draw order alone, as before. RX_VK_DLSS_ACTOR_REACH=<world units a second> (60): how far a
// copy may move and still pair with itself, times the time between the two frames (1/60 to 1/30 s): at most 2 units at the
// default, under the stones' 2.3 spacing (past it, draw order pairs a row of stones each with its neighbour again).
bool place_pairing() {
    static const bool on = env_switch("RX_VK_DLSS_ACTOR_PLACE") != 0;
    return on;
}

/// (Triforce) Copies without a place (not skinned: trees, rocks, pieces of ground) of a model drawn more than once get the
/// camera's motion (capture_motion, dlss_actor::unsure_copies): by their n-th draw, one took its neighbour's positions as its
/// own frame before whenever the game drew them in another order, and frame generation drew it part way to the neighbour.
/// RX_VK_DLSS_COPY_ORDER=1: by their n-th draw, as before
bool copy_order() {
    static const bool on = [] {
        const bool v = env_switch("RX_VK_DLSS_COPY_ORDER") > 0;
        if (v) logf("vk: actor motion: copies without a place pair by draw order (RX_VK_DLSS_COPY_ORDER=1)");
        return v;
    }();
    return on;
}

/// This upscale's reach (dlss_actor::place_reach), the time since the last one's taken
float pairs_reach(State& s) {
    static const float speed = [] {
        const char* e = getenv("RX_VK_DLSS_ACTOR_REACH");
        if (!e || !*e) return 60.0f;
        char* end = nullptr;
        const float v = strtof(e, &end);
        const bool ok = end != e && !*end && std::isfinite(v) && v >= 0.0f;
        logf("vk: actor motion: copies of a model pair within %g world units a second (RX_VK_DLSS_ACTOR_REACH=%s%s)",
             ok ? (double)v : 60.0, e, ok ? "" : ": not a number of 0 or more, so the default");
        return ok ? v : 60.0f;
    }();
    const auto taken = std::chrono::steady_clock::now();
    const double between = s.pairs_time == std::chrono::steady_clock::time_point{}
                               ? 1.0 / 60.0 : std::chrono::duration<double>(taken - s.pairs_time).count();
    s.pairs_time = taken;
    return dlss_actor::place_reach(speed, between);
}

/// Which of the frame before's draws each of this frame's pairs with. keys[i]: this frame's draw's key (dlss_actor::key),
/// placed[i] and places[i * 3]: its place when it has one (left out: not of the scene's depth, so not paired); then: the
/// frame before's draws with a place. Out: look[i], the frame before's key to take (has[i] 0: none, the camera's motion).
/// by_origin[i]: its place is its object's origin (not skinned): unsure[i] is then set when its pair is not a sure one
/// (dlss_actor::ambiguous_by_place), or its model had no copy with a place the frame before (nothing to pair by): the camera's
/// motion for it, as for any copy without a place of a model with copies
void pair_copies(const std::vector<uint64_t>& keys, const std::vector<char>& placed, const std::vector<float>& places,
                 const std::vector<char>& by_origin, const std::vector<State::PlacedBefore>& then, float reach,
                 std::vector<uint64_t>& look, std::vector<char>& has, std::vector<char>& unsure) {
    const size_t n = keys.size();
    look.assign(keys.begin(), keys.end());
    has.assign(n, 1);
    unsure.assign(n, 0);
    if (!place_pairing()) return;
    // ((Triforce, 12-03) by model, flat: the frame before's copies and this frame's placed draws sorted by model (stable: each
    // model's in the order they came, as before), each model's runs paired; the arrays kept from frame to frame. As an
    // unordered_map of models, four vectors each, and a map of the keys taken, a frame took hundreds of allocations: with
    // DLSS, ~30% of capture_motion's time was the heap (his spot). The same pairs: each model is paired alone)
    struct ThenE { uint64_t model; uint32_t at; };   // (then's index)
    struct NowE { uint64_t model; uint32_t i; };      // (the draw's index)
    static thread_local std::vector<ThenE> te;
    static thread_local std::vector<NowE> ne;
    static thread_local std::vector<dlss_actor::Placed> c_now, c_then;
    static thread_local std::vector<uint64_t> c_key, by_place;
    static thread_local std::vector<char> decided, paired;
    static thread_local FlatMap<uint64_t, char> taken;   // (the frame before's draws paired by place: not another's by n-th too)
    te.clear(), ne.clear();
    for (size_t k = 0; k < then.size(); k++) te.push_back({then[k].key >> 8, (uint32_t)k});
    if (te.empty()) {   // (none had a place the frame before: by draw order, as before)
        for (size_t i = 0; i < n; i++) unsure[i] = placed[i] && by_origin[i];
        return;
    }
    std::stable_sort(te.begin(), te.end(), [](const ThenE& a, const ThenE& b) { return a.model < b.model; });
    const auto then_of = [&](uint64_t model) {   // (the model's run in te: [lo, hi))
        auto lo = std::lower_bound(te.begin(), te.end(), model, [](const ThenE& e, uint64_t m) { return e.model < m; });
        auto hi = lo;
        while (hi != te.end() && hi->model == model) ++hi;
        return std::make_pair(lo, hi);
    };
    decided.assign(n, 0), by_place.assign(n, 0), paired.assign(n, 0);
    capture_tables::empty_for_next(taken);
    for (size_t i = 0; i < n; i++) {
        if (!placed[i]) continue;
        const uint64_t model = keys[i] >> 8;
        const auto r = then_of(model);
        if (r.first == r.second) {   // (its model had no copy with a place the frame before: by its n-th, a guess for a copy by origin)
            unsure[i] = by_origin[i];
            continue;
        }
        ne.push_back({model, (uint32_t)i});
        decided[i] = 1;
    }
    std::stable_sort(ne.begin(), ne.end(), [](const NowE& a, const NowE& b) { return a.model < b.model; });
    for (size_t a0 = 0; a0 < ne.size();) {
        const uint64_t model = ne[a0].model;
        size_t a1 = a0;
        while (a1 < ne.size() && ne[a1].model == model) a1++;
        const auto r = then_of(model);
        c_now.clear(), c_then.clear(), c_key.clear();
        for (size_t a = a0; a < a1; a++) {
            const size_t i = ne[a].i;
            c_now.push_back({{places[i * 3], places[i * 3 + 1], places[i * 3 + 2]}, (int)(keys[i] & 0xff)});
        }
        for (auto it = r.first; it != r.second; ++it) {
            const State::PlacedBefore& p = then[it->at];
            c_then.push_back({{p.place[0], p.place[1], p.place[2]}, (int)(p.key & 0xff)});
            c_key.push_back(p.key);
        }
        const std::vector<int> pairs = dlss_actor::pair_by_place(c_now, c_then, reach);
        const std::vector<char> doubtful = dlss_actor::ambiguous_by_place(c_now, c_then, pairs);
        for (size_t a = 0; a < pairs.size(); a++)
            if (by_origin[ne[a0 + a].i] && doubtful[a]) unsure[ne[a0 + a].i] = 1;
        for (size_t a = 0; a < pairs.size(); a++)
            if (pairs[a] >= 0) {
                const size_t i = ne[a0 + a].i;
                by_place[i] = c_key[pairs[a]], paired[i] = 1, taken[c_key[pairs[a]]] = 1;
            }
        a0 = a1;
    }
    for (size_t i = 0; i < n; i++) {
        if (decided[i]) look[i] = by_place[i], has[i] = paired[i];
        else has[i] = taken.find(keys[i]) == nullptr;
    }
}

/// The redraws' layout, once: the cameras' buffer and the scene's depth (pushed), and the vertex stage's push constants (the
/// bones' Push, the stored positions' CapturePush in its first bytes). False: none, the motion stays the camera's
bool make_redraw_layout() {
    State& s = st();
    if (s.actor_layout) return true;
    if (s.layout_tried) return false;
    s.layout_tried = true;
    VkPhysicalDeviceFeatures2 f{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    vkGetPhysicalDeviceFeatures2(dev.physical, &f);
    if (!dev.vk12.bufferDeviceAddress || !f.features.shaderInt64) {   // (its shaders read the game's buffers by their addresses)
        logf("vk: upscaler: no buffer device addresses or 64-bit integers in shaders: camera motion alone");
        return false;
    }
    VkDescriptorSetLayoutBinding b[4]{};
    b[0] = {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    b[1] = {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    // ((Triforce) the scene's colour before and after the selected draws: the blended redraws' cover)
    b[2] = {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    b[3] = {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
    li.bindingCount = 4, li.pBindings = b;
    VkDescriptorSetLayout set{};
    if (vkCreateDescriptorSetLayout(dev.device, &li, nullptr, &set) != VK_SUCCESS) return false;
    static_assert(sizeof(ActorPush) >= sizeof(dlss_actor::CapturePush), "the redraws' push constants");
    const VkPushConstantRange pr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(ActorPush)};
    VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pi.setLayoutCount = 1, pi.pSetLayouts = &set, pi.pushConstantRangeCount = 1, pi.pPushConstantRanges = &pr;
    if (vkCreatePipelineLayout(dev.device, &pi, nullptr, &s.actor_layout) != VK_SUCCESS) return s.actor_layout = VK_NULL_HANDLE, false;
    return true;
}

/// A redraw's pipeline: a vertex stage, then dlss_actor.frag into the motion (RG16F). per_draw: the topology and primitive
/// restart set for each draw, as the game drew it (the stored positions'; the bones' draw triangle lists). depth: ((Triforce)
/// a second colour attachment, R32F, written R only and blended with MAX (dlss_actor.frag's depth_out)
VkPipeline make_redraw(const uint32_t* vcode, size_t vsize, bool per_draw, bool depth = false) {
    State& s = st();
    VkShaderModule m[2]{};
    const uint32_t* code[2] = {vcode, DLSS_ACTOR_FRAG_SPV};
    const size_t size[2] = {vsize, sizeof DLSS_ACTOR_FRAG_SPV};
    for (int i = 0; i < 2; i++) {
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        mi.codeSize = size[i], mi.pCode = code[i];
        if (vkCreateShaderModule(dev.device, &mi, nullptr, &m[i]) != VK_SUCCESS) {
            if (i) vkDestroyShaderModule(dev.device, m[0], nullptr);
            return VK_NULL_HANDLE;
        }
    }
    VkPipelineShaderStageCreateInfo stages[2]{};
    for (int i = 0; i < 2; i++) {
        stages[i] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
        stages[i].module = m[i], stages[i].pName = "main";
    }
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL, rs.cullMode = VK_CULL_MODE_NONE, rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState ba[2]{};
    ba[0].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT;
    // (the depth is reversed, nearer greater: MAX keeps what is there where that is nearer; the image is not sampled here)
    ba[1].colorWriteMask = VK_COLOR_COMPONENT_R_BIT, ba[1].blendEnable = VK_TRUE;
    ba[1].srcColorBlendFactor = ba[1].dstColorBlendFactor = ba[1].srcAlphaBlendFactor = ba[1].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    ba[1].colorBlendOp = ba[1].alphaBlendOp = VK_BLEND_OP_MAX;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = depth ? 2 : 1, cb.pAttachments = ba;
    const VkDynamicState dyn[4] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY,
                                   VK_DYNAMIC_STATE_PRIMITIVE_RESTART_ENABLE};
    VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    ds.dynamicStateCount = per_draw ? 4 : 2, ds.pDynamicStates = dyn;
    const VkFormat format[2] = {VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_R32_SFLOAT};
    VkPipelineRenderingCreateInfo ri{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    ri.colorAttachmentCount = depth ? 2 : 1, ri.pColorAttachmentFormats = format;
    VkGraphicsPipelineCreateInfo gi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gi.pNext = &ri;
    gi.stageCount = 2, gi.pStages = stages;
    gi.pVertexInputState = &vi, gi.pInputAssemblyState = &ia, gi.pViewportState = &vp, gi.pRasterizationState = &rs;
    gi.pMultisampleState = &ms, gi.pColorBlendState = &cb, gi.pDynamicState = &ds, gi.layout = s.actor_layout;
    VkPipeline pipe = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(dev.device, VK_NULL_HANDLE, 1, &gi, nullptr, &pipe) != VK_SUCCESS) pipe = VK_NULL_HANDLE;
    for (VkShaderModule x : m) vkDestroyShaderModule(dev.device, x, nullptr);
    return pipe;
}

/// The bones' redraw pipeline, once (false: none, the motion stays the camera's)
bool make_actor_pipeline() {
    State& s = st();
    if (s.actor) return true;
    if (s.actor_tried) return false;
    s.actor_tried = true;
    if (!make_redraw_layout()) return false;
    s.actor = make_redraw(DLSS_ACTOR_VERT_SPV, sizeof DLSS_ACTOR_VERT_SPV, false);
    if (!s.actor) logf("vk: upscaler: the actor motion's pipeline was not made: camera motion alone");
    return s.actor != VK_NULL_HANDLE;
}

/// The stored positions' redraw pipeline, once (false: none)
bool make_capture_pipeline() {
    State& s = st();
    if (s.capture) return true;
    if (s.capture_tried) return false;
    s.capture_tried = true;
    if (!make_redraw_layout()) return false;
    s.capture = make_redraw(DLSS_CAPTURE_VERT_SPV, sizeof DLSS_CAPTURE_VERT_SPV, true);
    if (!s.capture) logf("vk: upscaler: the captured motion's pipeline was not made: camera motion alone");
    return s.capture != VK_NULL_HANDLE;
}

/// ((Triforce) The capture pipeline with the depth attachment, once (false: none, or the
/// depth cannot be blended on this device: the blended draws write no depth)
bool make_capture_depth_pipeline() {
    State& s = st();
    if (s.capture_depth) return true;
    if (s.capture_depth_tried) return false;
    s.capture_depth_tried = true;
    VkFormatProperties fp{};
    vkGetPhysicalDeviceFormatProperties(dev.physical, VK_FORMAT_R32_SFLOAT, &fp);
    const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT;
    if ((fp.optimalTilingFeatures & need) != need) return logf("vk: blended depth: R32F cannot be blended here: no depth written"), false;
    if (!make_redraw_layout()) return false;
    s.capture_depth = make_redraw(DLSS_CAPTURE_VERT_SPV, sizeof DLSS_CAPTURE_VERT_SPV, true, true);
    if (!s.capture_depth) logf("vk: blended depth: the pipeline was not made: no depth written");
    return s.capture_depth != VK_NULL_HANDLE;
}

/// A range of guest memory as this recording binds it, by its device address (the pools and their mirrors have them)
uint64_t device_address(const BufferRef& r) {
    if (!r) return 0;
    VkBufferDeviceAddressInfo da{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
    da.buffer = r.buffer;
    const VkDeviceAddress base = vkGetBufferDeviceAddress(dev.device, &da);
    return base ? base + r.offset : 0;
}

/// The redraws' tolerance word (dlss_actor.h kToleranceWord): a pixel is the draw's where its distance from the camera is
/// within this many thousandths of the scene's there (1%; RX_VK_DLSS_ACTOR_TOL). In depth buffer steps (64) as before, the
/// redrawn characters met the scene in stripes, rounding apart; in distance a character is still told from a wall behind
/// it. Without a plain perspective projection: 64 steps. RX_VK_DLSS_DEBUG=actors: the pixels given their own motion marked
uint32_t redraw_tolerance() {
    static const uint32_t tolerance = env_switch("RX_VK_DLSS_ACTOR_TOL") >= 0 ? (uint32_t)env_switch("RX_VK_DLSS_ACTOR_TOL") : 10;
    static const char* const debug = getenv("RX_VK_DLSS_DEBUG");
    static const bool own = debug && !strcmp(debug, "characters");   // (=characters: the marks alone, on grey)
    static const bool mark = own || (debug && !strcmp(debug, "actors"));
    return (tolerance & ~(dlss_actor::kMarkBit | dlss_actor::kOwnBit)) | (mark ? dlss_actor::kMarkBit : 0u) |
           (own ? dlss_actor::kOwnBit : 0u);
}

/// ((Triforce, FSR3-03) Where the redraws draw and what they go by: the motion image (RG16F, a colour attachment, GENERAL),
/// the frame the history is of (the frame before's positions and poses are used only when they are that frame's) and that
/// frame's jitter in clip space. The chain's own images and state (chain), or AMD FSR 3.1's inputs' (fsr3_motion)
struct RedrawTarget {
    VkImageView motion = VK_NULL_HANDLE;
    uint64_t last = 0;
    const float* jitter_before = nullptr;
};

/// The scene's colour before and after the selected draws, and the cover's threshold, for a redraw that keeps to the pixels they painted
/// ((Triforce) null: the redraw covers nothing)
struct CoverViews {
    VkImageView before = VK_NULL_HANDLE, after = VK_NULL_HANDLE;
    uint32_t threshold = 0;
};

/// A redraw into the motion begun: the cameras' buffer written (this frame's as drawn, the frame before's without its jitter
/// (before), this frame's jitter, the render size, the view and projection, the planes, the tolerance, the frame before's
/// jitter (jitter_before: the stored positions'; null none), the prep pass's reproject), pipe bound with it and the scene's depth, the motion the
/// target (motion: the chain's, or FSR 3.1's inputs'). depth, percent: ((Triforce) pipe is the one with
/// the second attachment, which is depth, and the shader moves what it writes there that many percent nearer. False: nothing begun
bool begin_redraw(VkCommandBuffer cmd, VkPipeline pipe, const Camera& cam, const float* before, const float* jitter_before,
                  const float* reproject, uint32_t rw, uint32_t rh, VkImageView dview, VkImageView motion, uint32_t mode = 0,
                  VkImageView depth = VK_NULL_HANDLE, float percent = 0.0f, const CoverViews* cover = nullptr) {
    State& s = st();
    State::Upload& u = s.uploads[s.upload_at];
    s.upload_at = (s.upload_at + 1) % (int)(sizeof s.uploads / sizeof s.uploads[0]);
    if (!u.buffer && !create_buffer_cached(dlss_actor::kHeadWords * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, u.buffer, u.memory, &u.map))
        return u = {}, false;
    float* head = (float*)u.map;
    std::memset(head, 0, dlss_actor::kHeadWords * 4);
    std::memcpy(head, cam.current, 64);
    std::memcpy(head + 16, before, 64);
    head[32] = cam.jitter[0], head[33] = cam.jitter[1], head[34] = (float)rw, head[35] = (float)rh;
    std::memcpy(head + 36, cam.view, sizeof cam.view), std::memcpy(head + 48, cam.proj, sizeof cam.proj);
    head[64] = cam.near_z, head[65] = cam.far_z;
    const uint32_t tolerance = redraw_tolerance();
    std::memcpy(head + dlss_actor::kToleranceWord, &tolerance, 4);
    // ((Triforce) the frame generator's redraws' depth mode (dlss_actor.h kModeUi, kModeFront; 0, the actor rule, is the zeros)
    // the shader reads this word)
    if (mode) std::memcpy(&head[dlss_actor::kUiWord], &mode, 4);
    if (jitter_before) head[dlss_actor::kJitterBeforeWord] = jitter_before[0], head[dlss_actor::kJitterBeforeWord + 1] = jitter_before[1];
    // (this frame's clip space to the frame before's, as the prep pass has it: the mark's comparison)
    std::memcpy(head + dlss_actor::kReprojectWord, reproject, 64);
    if (depth) head[dlss_actor::kDepthPercentWord] = percent;
    // (the cover's threshold: 0 covers nothing)
    if (cover) std::memcpy(head + dlss_actor::kCoverWord, &cover->threshold, 4);
    flush_mapped(u.memory, dlss_actor::kHeadWords * 4);
    VkRenderingAttachmentInfo ca[2]{{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO}, {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO}};
    ca[0].imageView = motion, ca[0].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    ca[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, ca[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    ca[1] = ca[0], ca[1].imageView = depth;
    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = {{0, 0}, {rw, rh}}, ri.layerCount = 1, ri.colorAttachmentCount = depth ? 2 : 1, ri.pColorAttachments = ca;
    vkCmdBeginRendering(cmd, &ri);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    const VkViewport viewport{0, 0, (float)rw, (float)rh, 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, {rw, rh}};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    const VkDescriptorBufferInfo bi{u.buffer, 0, dlss_actor::kHeadWords * 4};
    // ((Triforce, 12-05) the scene's depth read-only: its callers (chain, fsr3_motion) hold it so (depth_layouts.h))
    const VkDescriptorImageInfo ii{s.point, dview, depth_read_layout()};
    // (the cover's two pictures; without a cover the depth view stands in, which the shader does not read while the threshold is 0.
    // ((Triforce, 12-05) the stand-in is the depth view as ii has it, read-only: the cover's pictures are colour copies, GENERAL))
    const VkDescriptorImageInfo before_info = cover && cover->before ? VkDescriptorImageInfo{s.point, cover->before, VK_IMAGE_LAYOUT_GENERAL} : ii;
    const VkDescriptorImageInfo after_info = cover && cover->after ? VkDescriptorImageInfo{s.point, cover->after, VK_IMAGE_LAYOUT_GENERAL} : ii;
    VkWriteDescriptorSet w[4]{{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET},
                              {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
    w[0].dstBinding = 0, w[0].descriptorCount = 1, w[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, w[0].pBufferInfo = &bi;
    w[1].dstBinding = 1, w[1].descriptorCount = 1, w[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w[1].pImageInfo = &ii;
    w[2].dstBinding = 2, w[2].descriptorCount = 1, w[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w[2].pImageInfo = &before_info;
    w[3].dstBinding = 3, w[3].descriptorCount = 1, w[3].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w[3].pImageInfo = &after_info;
    vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s.actor_layout, 0, 4, w);
    return true;
}

constexpr uint64_t kPoseBytes = 4 << 20;   // (a pose buffer: 280 bones of 48 bytes are 13 KB a draw, 300 of them)

/// The skinned draws into the scene (cam's depth) with a pose of the frame before (the engine's last), drawn into the motion
/// image over the camera's motion. Each one's bones and origin, as the draw had them (read when it was recorded:
/// temporal_note_skinned_draw), go into this frame's pose buffer, for this frame and the next. They were copied on the GPU
/// at the upscale before, from where the game has them; by then the game could have written the next frame's pose there,
/// and the limbs that moved most were drawn where the scene was not: no motion of their own. before: the frame before's camera without its jitter. history:
/// the engine has the frame before. to: the motion drawn into, and the frame the history is of. Returns the draws drawn
int actor_motion(VkCommandBuffer cmd, const Camera& cam, const float* before, const float* reproject, uint32_t rw,
                 uint32_t rh, VkImageView dview, bool history, const RedrawTarget& to) {
    State& s = st();
    struct Timed {
        State& s;
        std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
        ~Timed() { s.actor_ns += (std::chrono::steady_clock::now() - t0).count(); }
    } timed{s};
    std::vector<State::Skin> skins = std::move(s.skins);
    s.skins.clear();
    // (Triforce: noted by the parallel replay's threads in the order they recorded them: in stream order again, each named by
    // its place among its model's draws in it, as on the replay thread alone. stream_order.h renumber)
    stream_order::renumber(skins, [](const State::Skin& k) { return k.k.stream_pos; },
                           [](State::Skin& k) -> uint64_t& { return k.key; });
    std::unordered_map<uint64_t, State::Pose> old = std::move(s.poses);
    s.poses.clear();
    if (motion_mode() != kMotionBones || skins.empty() || !make_actor_pipeline()) return 0;
    for (auto& b : s.pose_buffers)
        if (!b.buffer) {
            void* map = nullptr;
            if (!create_buffer_cached(kPoseBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                                      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, b.buffer, b.memory, &map) || !map)
                return b = {}, 0;
            b.map = (uint8_t*)map;
            b.address = device_address({b.buffer, 0, kPoseBytes, 0});
        }
    const uint64_t now = texture_frame_no();
    const State::PoseBuffer& here = s.pose_buffers[s.pose_at];
    std::vector<ActorPush> draws;
    std::vector<uint32_t> counts;
    uint32_t at = 0;
    // (RX_VK_DLSS_TRACE=<frames>: on vk_draw.cpp's traced frames, each skinned draw left out here and why)
    static const int trace_every = env_switch("RX_VK_DLSS_TRACE");
    const bool trace = trace_every > 0 && now % (uint64_t)trace_every == (uint64_t)trace_every / 2;
    const auto left = [&](const State::Skin& k, const char* why) {
        if (trace) logf("vk: dlss-trace actor left out: prog %016llx vb %llx n%d bones %llx: %s", (unsigned long long)k.k.program,
                        (unsigned long long)k.k.vbuf, k.k.count, (unsigned long long)k.k.bones, why);
    };
    // ((Triforce) which of the frame before's each pairs with: copies of a model by place, pair_copies)
    std::vector<uint64_t> keys(skins.size()), look;
    std::vector<char> placed(skins.size(), 0), has;
    std::vector<float> places(skins.size() * 3, 0.0f);
    std::vector<State::PlacedBefore> then;
    for (const auto& [key, p] : old)
        if (p.placed && p.frame == to.last) then.push_back({key, {p.place[0], p.place[1], p.place[2]}});
    for (size_t i = 0; i < skins.size(); i++) {
        const State::Skin& k = skins[i];
        keys[i] = k.key;
        if (k.k.depth != cam.depth || k.pose.size() != dlss_actor::kPoseHead + (size_t)k.nbones * 48) continue;
        dlss_actor::place_of(k.pose.data(), k.pose.data() + dlss_actor::kPoseHead, k.nbones, &places[i * 3]);
        placed[i] = 1;
    }
    std::vector<char> no_origin(skins.size(), 0), no_unsure;   // (skinned: every place is a pose's, never unsure)
    pair_copies(keys, placed, places, no_origin, then, pairs_reach(s), look, has, no_unsure);
    for (size_t i = 0; i < skins.size(); i++) {
        const State::Skin& k = skins[i];
        if (k.k.depth != cam.depth) {
            left(k, "another depth target than the scene's");
            continue;
        }
        const uint32_t bytes = dlss_actor::kPoseHead + k.nbones * 48;
        if (at + bytes > kPoseBytes) {
            left(k, "the pose buffer is full");
            break;
        }
        // (this frame's pose: as the draw had it; else from where the game has it now, its bones and its origin at the
        // object's 0x40)
        if (k.pose.size() == bytes) {
            std::memcpy(here.map + at, k.pose.data(), bytes);
            // (said a few times a run: a draw whose camera is not the scene's, which the redraw follows now)
            static int told_camera = 0;
            if (told_camera < 4 && (std::memcmp(k.pose.data() + 64, cam.proj, sizeof cam.proj) ||
                                    std::memcmp(k.pose.data() + 16, cam.view, sizeof cam.view))) {
                told_camera++;
                const float* p = (const float*)(k.pose.data() + 64);
                logf("vk: upscaler: actor %016llx drawn with another camera than the scene's: its projection z row %g %g %g %g, "
                     "the scene's %g %g %g %g%s", (unsigned long long)k.k.program, p[8], p[9], p[10], p[11], cam.proj[8],
                     cam.proj[9], cam.proj[10], cam.proj[11],
                     std::memcmp(k.pose.data() + 16, cam.view, sizeof cam.view) ? " (its view too)" : "");
            }
        } else {
            const BufferRef bones = gpu_buffer_bind(k.k.bones, (uint64_t)k.nbones * 48, false);
            const BufferRef origin = gpu_buffer_bind(k.k.object + 0x40, 12, false);
            if (!bones || !origin) {
                s.actor_skipped++;
                left(k, "its bones or origin are not bound");
                continue;
            }
            const VkBufferCopy c0{origin.offset, at, 12}, c1{bones.offset, at + dlss_actor::kPoseHead, (uint64_t)k.nbones * 48};
            vkCmdCopyBuffer(cmd, origin.buffer, here.buffer, 1, &c0);
            vkCmdCopyBuffer(cmd, bones.buffer, here.buffer, 1, &c1);
            // (the camera: the scene's, as before)
            std::memcpy(here.map + at + 16, cam.view, sizeof cam.view), std::memcpy(here.map + at + 64, cam.proj, sizeof cam.proj);
        }
        s.poses[k.key] = {at, k.nbones, now, s.pose_at, placed[i] != 0, {places[i * 3], places[i * 3 + 1], places[i * 3 + 2]}};
        const uint32_t mine = at;
        at += (bytes + 15) & ~15u;
        const auto it = has[i] ? old.find(look[i]) : old.end();
        if (!history || it == old.end() || it->second.frame != to.last || it->second.nbones != k.nbones) {
            s.actor_skipped++;
            left(k, !history ? "no history" : !has[i] ? "no copy of its model the frame before within the reach (by place)"
                    : it == old.end() ? "not drawn the frame before (its key)"
                    : it->second.frame != to.last ? "its pose is older than the frame before" : "another bone count the frame before");
            continue;
        }
        // (the vertices and indices where the game has them: its buffers as this recording binds them)
        const uint64_t va = device_address(gpu_buffer_bind(k.k.vbuf, k.k.vsize, false));
        const bool arrays = k.k.itype == dlss_actor::kNoIndices;   // (no indices: a plain vertex array)
        const uint64_t ia = arrays ? 0 : device_address(gpu_buffer_bind(k.k.ibuf, (uint64_t)k.k.count << k.k.itype, false));
        if (!va || (!arrays && !ia) || va % 4 || k.k.count <= 0 || k.k.itype < 0 || k.k.itype > dlss_actor::kNoIndices) {
            s.actor_skipped++;
            left(k, "its vertices or indices are not bound");
            continue;
        }
        ActorPush a{};
        a.vertices = va, a.count = (uint32_t)std::min<uint64_t>(k.k.vsize / k.k.stride, UINT32_MAX);
        if (arrays) a.indices = 0, a.first = 0;
        else dlss_actor::index_start(ia, k.k.itype, &a.indices, &a.first);
        a.origins[0] = here.address + mine, a.origins[1] = s.pose_buffers[it->second.buf].address + it->second.at;
        a.bones[0] = a.origins[0] + dlss_actor::kPoseHead, a.bones[1] = a.origins[1] + dlss_actor::kPoseHead;
        a.nbones = k.nbones;
        a.itype = (uint32_t)k.k.itype, a.base_vertex = k.k.base_vertex;
        a.stride = k.k.stride / 4, a.pos = k.k.pos, a.sets = (uint32_t)k.k.sets;
        for (int i = 0; i < 2; i++) a.joints[i] = k.k.joints[i], a.weights[i] = k.k.weights[i];
        a.formats = k.k.formats;
        a.tolerance = redraw_tolerance();   // (dlss_actor.frag reads it from the cameras' buffer: begin_redraw)
        draws.push_back(a);
        counts.push_back((uint32_t)k.k.count);
    }
    if (at) flush_mapped_range(here.memory, 0, at);   // (the poses written here, for the GPU)
    s.pose_at = (s.pose_at + 1) % (int)(sizeof s.pose_buffers / sizeof s.pose_buffers[0]);
    if (draws.empty()) return 0;
    full_barrier(cmd);   // (the poses copied)
    if (!begin_redraw(cmd, s.actor, cam, before, nullptr, reproject, rw, rh, dview, to.motion)) return 0;
    for (size_t i = 0; i < draws.size(); i++) {   // (vertex i of a draw is its i-th index)
        vkCmdPushConstants(cmd, s.actor_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof draws[i], &draws[i]);
        vkCmdDraw(cmd, counts[i], 1, 0, 0);
    }
    vkCmdEndRendering(cmd);
    s.actor_draws += draws.size(), s.actor_frames++;
    return (int)draws.size();
}

// ---- capture motion: every draw into the scene drawn again from the positions its vertex stage stored ----

constexpr int kCaptureBuffers = (int)(sizeof(State::capture_buffers) / sizeof(State::CaptureBuffer));
constexpr uint64_t kCaptureMost = 256ull << 20;     // (a frame's buffer grows to this at most)
constexpr uint32_t kCaptureMostSlots = 1u << 20;    // (a draw's)

/// ((Triforce) a UI piece that is not drawn for lack of its own frame's present (stamp: Captured::frame): counted, and
/// said at the first and then every 600th, as the pieces' motion would have been another frame's
void ui_refuse(State& s) {
    if (s.ui_refused++ % 600 == 0)
        logf("vk: upscaler: a tagged UI piece's stored positions were of another frame than the one the generator reads: left out "
             "(%llu so far)", (unsigned long long)s.ui_refused);
}

/// (the same for a blended draw (CaptureDraw::blended), counted apart)
void blended_refuse(State& s) {
    if (s.blended_refused++ % 600 == 0)
        logf("vk: frame generation motion: a blended draw's stored positions were of another frame than the one the generator reads: "
             "left out (%llu so far)", (unsigned long long)s.blended_refused);
}

/// ((Triforce) The fallback for the picture after the selected draws, before the captures are taken: the scene's colour as it is now,
/// for the frame the blended draws among them were recorded in, when the run's end made no copy of its own. Outside a pass
static void cover_take(VkCommandBuffer cmd) {
    uint64_t key = ~0ull;
    for (const State::Captured& k : st().captured)
        if (k.k.blended) key = k.frame;
    cover_after(cmd, key);
}

/// This frame's stored draws, taken at its upscale; the ring moves on (the next frame's go into the next buffer, made again
/// larger when this one ran out)
std::vector<State::Captured> take_captures() {
    State& s = st();
    std::vector<State::Captured> c = std::move(s.captured);
    s.captured.clear(), s.captured_models.clear(), s.blended_models.clear(), capture_tables::empty_for_next(s.capture_first);
    std::swap(s.multi_before, s.multi_now), capture_tables::empty_for_next(s.multi_now);
    // ((Triforce, UPS-02) the next frame's list at this frame's size from its start: moved from, it grew from nothing again
    // every frame, a dozen times over)
    s.captured.reserve(capture_tables::room(c.size(), s.capture_tables_kept));
    // ((Triforce) the UI pieces apart (and the blended draws, CaptureDraw::blended: never the upscaler's): the scene's naming and pairing never see them, and theirs not the scene's.
    // They are not taken here: a bubble is recorded in the HUD stage, after this, and ui_motion takes the frame's at its present.
    // Those of this frame already recorded stay in the list for it; an earlier frame's that no present drew are let go)
    const auto scene_end = std::stable_partition(c.begin(), c.end(), [](const State::Captured& k) { return fgbm_chain_keeps(k.k.ui, k.k.blended); });
    const uint64_t now = texture_frame_no();
    for (auto it = scene_end; it != c.end(); ++it) {
        if (it->frame == now) s.captured.push_back(std::move(*it));
        else if (!it->used) it->k.blended ? blended_refuse(s) : ui_refuse(s);
    }
    c.erase(scene_end, c.end());
    // (what stays is of this frame: the next frame's first capture is not a frame later than the list's, though the list is not empty)
    s.capture_frame = fgbm_capture_frame_after_take(s.capture_frame, now, !s.captured.empty());
    // (Triforce: in stream order and named again, as the skinned draws are in actor_motion)
    stream_order::renumber(c, [](const State::Captured& k) { return k.k.stream_pos; },
                           [](State::Captured& k) -> uint64_t& { return k.key; });
    s.capture_bytes_peak = std::max(s.capture_bytes_peak, s.capture_used);
    s.capture_at = (s.capture_at + 1) % kCaptureBuffers;
    s.capture_used = 0;
    if (s.capture_full && s.capture_want && s.capture_want < kCaptureMost) {
        s.capture_want = std::min(s.capture_want * 2, kCaptureMost);
        logf("vk: upscaler: a frame's draws stored more positions than their buffer holds: %llu MB from now on",
             (unsigned long long)(s.capture_want >> 20));
    }
    s.capture_full = false;
    State::CaptureBuffer& next = s.capture_buffers[s.capture_at];
    if (next.buffer && next.size < s.capture_want) {   // (a few frames old: let go, made again at the size wanted)
        const State::CaptureBuffer gone = next;
        later([gone] { destroy_buffer(gone.buffer, gone.memory); });
        next = {};
    }
    return c;
}

/// The draws that stored their positions this frame (caps) drawn again into the motion over the camera's, where they were
/// drawn the frame before too (the same draw: dlss_actor::key), from those positions: their own motion, whatever moved
/// them. before: the frame before's camera without its jitter; history: the engine has the frame before; to: the motion
/// drawn into, the frame the history is of and its jitter. Returns the draws drawn
int capture_motion(VkCommandBuffer cmd, const Camera& cam, const float* before, const float* reproject, uint32_t rw,
                   uint32_t rh, VkImageView dview, bool history, const std::vector<State::Captured>& caps,
                   const RedrawTarget& to) {
    State& s = st();
    struct Timed {
        State& s;
        std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
        ~Timed() { s.actor_ns += (std::chrono::steady_clock::now() - t0).count(); }
    } timed{s};
    s.captured_before.turn();   // ((Triforce, UPS-02) what the last call put is the frame before's now: before())
    // (the frame before's are of the frame the engine last drew: else a gap, and their positions are older)
    const bool old_ok = history && s.captured_frame && s.captured_frame == to.last;
    s.captured_frame = texture_frame_no();
    for (const auto& c : caps)
        if (c.k.depth == cam.depth) s.captured_before.put(c.key, c);
    // ((Triforce) which of the frame before's each pairs with: copies of a skinned model by place, pair_copies)
    // ((Triforce, 12-03) the frame's arrays kept from frame to frame (one thread a frame): a dozen allocations a frame less)
    static thread_local std::vector<uint64_t> keys, look;
    static thread_local std::vector<char> placed, has, by_origin, origin_unsure;
    static thread_local std::vector<float> places;
    static thread_local std::vector<State::PlacedBefore> then;
    keys.assign(caps.size(), 0), look.clear();
    placed.assign(caps.size(), 0), has.clear(), by_origin.assign(caps.size(), 0), origin_unsure.clear();
    places.assign(caps.size() * 3, 0.0f);
    then.clear();
    if (old_ok) then.swap(s.placed_before);   // (placed_before takes then's storage, emptied below)
    s.placed_before.clear();
    // ((Triforce) the copies without a skin, of a model with copies (drawn 2+ times this frame, or its 2nd the frame before),
    // whose object's origin was read are placed by it. A model drawn once keeps its own pairing: it may move fast)
    const bool by_place = !copy_order();   // (recorded also without history: the next frame pairs by it)
    std::vector<char> origin_set(caps.size(), 0);
    if (by_place) {
        std::vector<uint64_t> scene_keys;
        std::vector<char> readable;
        std::vector<size_t> scene_at;
        for (size_t i = 0; i < caps.size(); i++)
            if (caps[i].k.depth == cam.depth && !caps[i].placed)
                scene_keys.push_back(caps[i].key), readable.push_back(caps[i].origin_ok), scene_at.push_back(i);
        const std::vector<char> w = dlss_actor::place_by_origin(
            scene_keys, readable, [&](uint64_t k) { return s.captured_before.before(k) != nullptr; });
        for (size_t j = 0; j < w.size(); j++) origin_set[scene_at[j]] = w[j];
    }
    for (size_t i = 0; i < caps.size(); i++) {
        const State::Captured& c = caps[i];
        keys[i] = c.key;
        if (c.k.depth != cam.depth) continue;
        if (c.placed) {
            placed[i] = 1;
            for (int a = 0; a < 3; a++) places[i * 3 + a] = c.place[a];
        } else if (origin_set[i]) {
            placed[i] = by_origin[i] = 1;
            for (int a = 0; a < 3; a++) places[i * 3 + a] = c.origin[a];
        }
        if (placed[i]) s.placed_before.push_back({c.key, {places[i * 3], places[i * 3 + 1], places[i * 3 + 2]}});
    }
    pair_copies(keys, placed, places, by_origin, then, pairs_reach(s), look, has, origin_unsure);
    // ((Triforce) a copy without a place of a model drawn more than once: its n-th the frame before is a guess, the camera's
    // motion instead. dlss_actor::unsure_copies)
    std::vector<char> unsure(caps.size(), 0);
    if (old_ok && !copy_order()) {
        std::vector<uint64_t> scene_keys;
        std::vector<char> scene_placed;
        std::vector<size_t> scene_at;
        for (size_t i = 0; i < caps.size(); i++)
            if (caps[i].k.depth == cam.depth)
                scene_keys.push_back(keys[i]), scene_placed.push_back(placed[i]), scene_at.push_back(i);
        const std::vector<char> u = dlss_actor::unsure_copies(
            scene_keys, scene_placed, [&](uint64_t k) { return s.captured_before.before(k) != nullptr; });
        for (size_t j = 0; j < u.size(); j++) unsure[scene_at[j]] = u[j];
        std::unordered_set<uint64_t> then_keys;
        for (const auto& p : then) then_keys.insert(p.key);
        const std::vector<char> lost = dlss_actor::lost_second_copy(
            keys, by_origin, [&](uint64_t k) { return s.captured_before.before(k) != nullptr; },
            [&](uint64_t k) { return then_keys.count(k) != 0; });
        for (size_t i = 0; i < caps.size(); i++) unsure[i] = unsure[i] || origin_unsure[i] || lost[i];
    }
    // (RX_VK_DLSS_TRACE=<frames>: on vk_draw.cpp's traced frames, each stored draw left out here and why)
    static const int trace_every = env_switch("RX_VK_DLSS_TRACE");
    const uint64_t now = texture_frame_no();
    const bool trace = trace_every > 0 && now % (uint64_t)trace_every == (uint64_t)trace_every / 2;
    const auto left = [&](const State::Captured& c, const char* why) {
        if (trace) logf("vk: dlss-trace capture left out: prog %016llx vb %llx ib %llx n%d: %s", (unsigned long long)c.k.program,
                        (unsigned long long)c.k.vbuf, (unsigned long long)c.k.ibuf, c.k.count, why);
    };
    // (RX_VK_DLSS_TRACE: the 8 models with most copies placed by their object's origin: whether that origin is a place. key>>8,
    // copies, how many differ, how many are flagged (unsure), the least and greatest distance between two of them)
    if (trace && by_place) {
        struct Group {
            uint64_t model;
            std::vector<dlss_actor::Placed> at;
            int flagged = 0;
        };
        std::unordered_map<uint64_t, size_t> index;
        std::vector<Group> groups;
        for (size_t i = 0; i < caps.size(); i++) {
            if (caps[i].k.depth != cam.depth || caps[i].placed || !caps[i].origin_ok) continue;   // (by origin, or over the cap)
            const auto it = index.emplace(keys[i] >> 8, groups.size());
            if (it.second) groups.push_back({keys[i] >> 8, {}, 0});
            Group& g = groups[it.first->second];
            g.at.push_back({{caps[i].origin[0], caps[i].origin[1], caps[i].origin[2]}, (int)(keys[i] & 0xff)});
            g.flagged += old_ok && unsure[i];
        }
        std::sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) { return a.at.size() > b.at.size(); });
        for (size_t g = 0; g < groups.size() && g < 8; g++) {
            const bool over = groups[g].at.size() > dlss_actor::kCopyCap;   // (not paired by place: all flagged, nothing measured)
            const dlss_actor::Spread sp = over ? dlss_actor::Spread{} : dlss_actor::origin_spread(groups[g].at);
            if (over)
                logf("vk: dlss-trace f%llu copy origins: model %llx copies %zu over cap (camera motion for all)%s", (unsigned long long)now,
                     (unsigned long long)groups[g].model, groups[g].at.size(), old_ok ? "" : " (no history)");
            else
                logf("vk: dlss-trace f%llu copy origins: model %llx copies %zu distinct %d flagged %d gap min %g max %g%s",
                     (unsigned long long)now, (unsigned long long)groups[g].model, groups[g].at.size(), sp.distinct, groups[g].flagged,
                     (double)sp.min_gap, (double)sp.max_gap, old_ok ? "" : " (no history)");
        }
    }
    if (caps.empty() || !make_capture_pipeline()) return 0;
    struct Redraw {
        dlss_actor::CapturePush push;
        const State::Captured* c;
        BufferRef ib;
    };
    std::vector<Redraw> draws;
    draws.reserve(caps.size());
    for (size_t i = 0; i < caps.size(); i++) {
        const State::Captured& c = caps[i];
        if (c.k.depth != cam.depth) {
            left(c, "another depth target than the scene's");
            continue;
        }
        if (unsure[i]) {
            s.actor_skipped++;
            left(c, "a copy of a model drawn more than once, with no place to pair by");
            continue;
        }
        const State::Captured* const was = old_ok && has[i] ? s.captured_before.before(look[i]) : nullptr;
        if (!was) {
            s.actor_skipped++;
            left(c, !old_ok ? "no history" : !has[i] ? "no copy of its model the frame before within the reach (by place)"
                    : "not drawn the frame before (its key)");
            continue;
        }
        // (its indices where the game has them, as this recording binds them: the same as it drew with)
        BufferRef ib{};
        if (c.k.itype != dlss_actor::kNoIndices) {
            ib = gpu_buffer_bind(c.k.ibuf, (uint64_t)c.k.count << c.k.itype, false);
            if (!ib) {
                s.actor_skipped++;
                left(c, "its indices are not bound");
                continue;
            }
        }
        const State::Captured& o = *was;
        dlss_actor::CapturePush push{c.address, o.address, c.first, o.first, c.count, o.count, {}, {}};
        for (int i = 0; i < 2; i++) {
            push.jitter_now[i] = c.own ? c.jitter[i] : cam.jitter[i];
            push.jitter_before[i] = o.own ? o.jitter[i] : to.jitter_before[i];
        }
        if (c.own && (c.jitter[0] != cam.jitter[0] || c.jitter[1] != cam.jitter[1])) s.capture_unjittered++;
        draws.push_back({push, &c, ib});
    }
    if (draws.empty()) return 0;
    static const bool probe_on = env_switch("RX_VK_DLSS_PROBE") > 0;
    constexpr uint32_t kProbeSlots = 256;
    if (probe_on && s.probes_told < 300) {
        State::Probe& pr = s.probes[s.probe_at];
        s.probe_at = (s.probe_at + 1) % 8;
        if (pr.used) {   // (eight frames old: the GPU is past it)
            // (each vertex: its own motion, from where it is to where it was, and the camera's, its position now through the
            // reprojection, both in render pixels as the passes make them)
            const float* v = (const float*)pr.map;
            double most = 0.0, sum = 0.0, moved = 0.0;
            double worst[4]{};
            int n = 0;
            for (uint32_t i = 0; i < pr.count; i++) {
                const float* a = v + i * 4;
                const float* b = v + (kProbeSlots + i) * 4;
                if (!(a[3] > 0.2f) || !(b[3] > 0.2f)) continue;
                const double nx = a[0] / a[3], ny = a[1] / a[3];
                if (std::fabs(nx) > 1.0 || std::fabs(ny) > 1.0) continue;   // (on screen)
                const double clip[4] = {a[0], a[1], 2.0 * a[2] - a[3], a[3]};   // (depth -1 to 1 again)
                double was[4];
                for (int r = 0; r < 4; r++) {
                    was[r] = 0.0;
                    for (int c = 0; c < 4; c++) was[r] += (double)pr.reproject[r * 4 + c] * clip[c];
                }
                if (!(was[3] > 1e-6)) continue;
                const double now_x = nx - pr.jitter_now[0], now_y = ny - pr.jitter_now[1];
                const double own_x = ((b[0] - pr.jitter_before[0] * b[3]) / b[3] - now_x) * 0.5 * pr.size[0];
                const double own_y = (now_y - (b[1] - pr.jitter_before[1] * b[3]) / b[3]) * 0.5 * pr.size[1];
                const double cam_x = (was[0] / was[3] - now_x) * 0.5 * pr.size[0];
                const double cam_y = (now_y - was[1] / was[3]) * 0.5 * pr.size[1];
                const double apart = std::max(std::fabs(own_x - cam_x), std::fabs(own_y - cam_y));
                if (apart > most) most = apart, worst[0] = own_x, worst[1] = own_y, worst[2] = cam_x, worst[3] = cam_y;
                sum += apart, moved = std::max(moved, std::max(std::fabs(cam_x), std::fabs(cam_y))), n++;
            }
            if (n && moved > 2.0) {
                s.probes_told++;
                logf("vk: capture probe: frame %llu draw %016llx, %d vertices on screen: its own motion and the camera's are at "
                     "most %.3f px apart (%.3f on average; the camera's motion up to %.1f px); the worst: own %.2f %.2f, the "
                     "camera's %.2f %.2f", (unsigned long long)pr.frame, (unsigned long long)pr.key, n, most, sum / n, moved,
                     worst[0], worst[1], worst[2], worst[3]);
            }
            pr.used = false;
        }
        if (!pr.buffer && !create_buffer_cached(kProbeSlots * 32, VK_BUFFER_USAGE_TRANSFER_DST_BIT, pr.buffer, pr.memory, &pr.map))
            pr = {};
        // (the draw with the most indices: a large piece of the world)
        const Redraw* big = &draws[0];
        for (const Redraw& d : draws)
            if (d.c->k.count > big->c->k.count) big = &d;
        const auto holder = [&](uint64_t address, uint64_t bytes) -> const State::CaptureBuffer* {
            for (const auto& b : s.capture_buffers)
                if (b.buffer && address >= b.address && address + bytes <= b.address + b.size) return &b;
            return nullptr;
        };
        // (the same vertices in both: the slots both frames have, from the later first)
        const uint32_t first = std::max(big->push.first_now, big->push.first_before);
        const uint32_t skip_now = first - big->push.first_now, skip_before = first - big->push.first_before;
        const uint32_t count = skip_now < big->push.count_now && skip_before < big->push.count_before
                                   ? std::min({big->push.count_now - skip_now, big->push.count_before - skip_before, kProbeSlots}) : 0;
        const uint64_t from_now = big->push.now + (uint64_t)skip_now * 16, from_before = big->push.before + (uint64_t)skip_before * 16;
        const State::CaptureBuffer* bn = holder(from_now, (uint64_t)count * 16);
        const State::CaptureBuffer* bb = holder(from_before, (uint64_t)count * 16);
        if (pr.buffer && count && bn && bb) {
            const VkBufferCopy c0{from_now - bn->address, 0, (uint64_t)count * 16};
            const VkBufferCopy c1{from_before - bb->address, kProbeSlots * 16, (uint64_t)count * 16};
            vkCmdCopyBuffer(cmd, bn->buffer, pr.buffer, 1, &c0);
            vkCmdCopyBuffer(cmd, bb->buffer, pr.buffer, 1, &c1);
            pr.frame = now, pr.key = big->c->key, pr.count = count;
            std::memcpy(pr.reproject, reproject, sizeof pr.reproject);
            for (int i = 0; i < 2; i++) pr.jitter_now[i] = big->push.jitter_now[i], pr.jitter_before[i] = big->push.jitter_before[i];
            pr.size[0] = (float)rw, pr.size[1] = (float)rh;
            pr.used = true;
            full_barrier(cmd);
        }
    }
    // (the positions the scene's draws stored: the prep pass's barrier is after them)
    if (!begin_redraw(cmd, s.capture, cam, before, to.jitter_before, reproject, rw, rh, dview, to.motion)) return 0;
    // ((Triforce, 11-21, the upscaler audit's UPS-03) the topology, the restart and the index buffer only where a draw's
    // differ from what the pass has set (redraw_state.h): each draw set all three before, three commands a draw of which
    // nearly all said what was set already. RX_VK_REDRAW_STATE=0: every draw sets them, as before
    static const bool set_every = redraw_state::every(getenv("RX_VK_REDRAW_STATE"));
    redraw_state::Pass set;
    set.all = set_every;
    for (const Redraw& d : draws) {   // (the same indices, base vertex and topology: VertexIndex names the same vertex)
        const CaptureDraw& k = d.c->k;
        vkCmdPushConstants(cmd, s.actor_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof d.push, &d.push);
        if (redraw_state::topology(set, (uint32_t)k.topology)) vkCmdSetPrimitiveTopology(cmd, k.topology);
        if (redraw_state::restart(set, k.restart)) vkCmdSetPrimitiveRestartEnable(cmd, k.restart ? VK_TRUE : VK_FALSE);
        if (k.itype != dlss_actor::kNoIndices) {
            const VkIndexType type = k.itype == 0 ? VK_INDEX_TYPE_UINT8_EXT : k.itype == 1 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
            if (redraw_state::index(set, (uint64_t)d.ib.buffer, (uint64_t)d.ib.offset, (uint32_t)type))
                vkCmdBindIndexBuffer(cmd, d.ib.buffer, d.ib.offset, type);
            vkCmdDrawIndexed(cmd, (uint32_t)k.count, 1, 0, k.base_vertex, 0);
        } else {
            vkCmdDraw(cmd, (uint32_t)k.count, 1, (uint32_t)k.base_vertex, 0);
        }
    }
    vkCmdEndRendering(cmd);
    s.actor_draws += draws.size(), s.actor_frames++, s.capture_draws += caps.size();
    return (int)draws.size();
}

/// The bones a skinned draw's vertices use (the largest joint with a weight, plus one), read once a model; 0 when its
/// buffers cannot be read
uint32_t bones_used(const SkinnedDraw& k) {
    if (k.count <= 0 || k.count > (1 << 20) || k.itype < 0 || k.itype > dlss_actor::kNoIndices || !k.stride) return 0;
    uint32_t lo = UINT32_MAX, hi = 0;
    if (k.itype == dlss_actor::kNoIndices) {   // (a plain vertex array: base_vertex to base_vertex + count - 1)
        lo = 0, hi = (uint32_t)k.count - 1;
    } else {
        std::vector<uint8_t> idx((size_t)k.count << k.itype);
        if (!memory_read_as_submitted(k.ibuf, idx.data(), idx.size())) return 0;
        for (int i = 0; i < k.count; i++) {
            uint32_t v = 0;
            std::memcpy(&v, idx.data() + ((size_t)i << k.itype), (size_t)1 << k.itype);
            lo = std::min(lo, v), hi = std::max(hi, v);
        }
    }
    const int64_t first = (int64_t)k.base_vertex + lo, n = (int64_t)hi - lo + 1;
    if (first < 0 || n > (1 << 20) || (uint64_t)(first + n) * k.stride > k.vsize) return 0;
    std::vector<uint8_t> v((size_t)n * k.stride);
    if (!memory_read_as_submitted(k.vbuf + (uint64_t)first * k.stride, v.data(), v.size())) return 0;
    uint32_t most = 0;
    for (int64_t i = 0; i < n; i++) {
        const uint8_t* q = v.data() + (size_t)i * k.stride;
        for (int set = 0; set < k.sets; set++)
            for (int j = 0; j < dlss_actor::set_count(k.formats, set); j++) {   // (1, 2 or 4; rigid: one, no weight)
                if (!(k.formats & dlss_actor::kRigid) && !q[k.weights[set] + j]) continue;
                uint32_t joint = 0;
                if (k.formats & (dlss_actor::kByteJoints << set)) joint = q[k.joints[set] + j];
                else std::memcpy(&joint, q + k.joints[set] + 2 * j, 2);
                most = std::max(most, joint + 1);
            }
    }
    return most;
}

/// A camera's planes and field of view from its projection (k.proj), for an engine that wants them (FSR's depth heuristics)
/// and the redraws' tolerance: an OpenGL-style projection, depth -1 to 1, P[2][2] = -(f + n) / (f - n) and P[2][3] =
/// -2fn / (f - n); 0 when they do not read as one
void camera_planes(Camera& k) {
    const float p11 = k.proj[5], p22 = k.proj[10], p23 = k.proj[11];
    const float n = p23 / (p22 - 1.0f), f = p23 / (p22 + 1.0f);
    const bool plain = std::isfinite(n) && n > 0.0f && p11 > 0.0f && (!std::isfinite(f) || f > n);
    k.near_z = plain ? n : 0.0f, k.far_z = plain ? (std::isfinite(f) ? f : 1e9f) : 0.0f;
    k.fov_y = plain ? 2.0f * std::atan(1.0f / p11) : 0.0f;
}

/// The chain's images and buffers let go (the engine's own: its release)
void drop_all() {
    State& s = st();
    for (Image* im : {&s.color, &s.depth, &s.motion, &s.output, &s.sharp, &s.base, &s.merged}) drop_image(*im);
    for (auto& pb : s.pose_buffers)   // (the actor motion's poses and cameras)
        if (pb.buffer) {
            const State::PoseBuffer gone = pb;
            later([gone] { destroy_buffer(gone.buffer, gone.memory); });
            pb = {};
        }
    for (auto& u : s.uploads)
        if (u.buffer) {
            const State::Upload gone = u;
            later([gone] { destroy_buffer(gone.buffer, gone.memory); });
            u = {};
        }
    for (auto& pr : s.probes)
        if (pr.buffer) {
            const State::Probe gone = pr;
            later([gone] { destroy_buffer(gone.buffer, gone.memory); });
            pr = {};
        }
    for (auto& b : s.capture_buffers)   // (the stored positions)
        if (b.buffer) {
            const State::CaptureBuffer gone = b;
            later([gone] { destroy_buffer(gone.buffer, gone.memory); });
            b = {};
        }
    s.poses.clear(), s.skins.clear(), s.model_bones.clear();
    s.captured.clear(), s.captured_models.clear(), s.blended_models.clear(), s.captured_before.clear(), s.index_ranges.clear();
    s.ui_before.clear(), s.blended_before.clear(), s.ui_frame = 0;
    s.capture_first.clear(), s.multi_now.clear(), s.multi_before.clear();
    s.capture_used = 0, s.captured_frame = 0;
    if (!s.depth_views.empty()) {
        auto old = std::move(s.depth_views);
        s.depth_views.clear();
        later([old] {
            for (const auto& [image, view] : old) vkDestroyImageView(dev.device, view, nullptr);
        });
    }
}

}  // namespace

void temporal_later(std::function<void()> f) { later(std::move(f)); }

// (local, RenoDX port) The scene's formats: the game's B10G11R11, and RGBA16F in a run where the host chose it for the scene's
// colour target (nx2/oot_patches.py patch_scene_format; host/nn_vi.c hos_scene_rgba16f, by the same rule: HOS_SCENE_RGBA16F,
// else HDR Native at the start with RenoDX's shaders in the build and not RX_VK_RENODX=0). Not the menu's HDR row as it is
// now, which can change in play while the target cannot. The scene's target can be RGBA16F while the image the upscale
// network reads, which the game's tone mapping writes, stays B10G11R11: either is the scene's here
bool temporal_scene_format(VkFormat f) {
    static const bool rgba16f_run = [] {
        if (const char* e = getenv("HOS_SCENE_RGBA16F")) return atoi(e) != 0;
        return renodx_built() && hdr_at_start == 2 && renodx_chosen();
    }();
    return f == VK_FORMAT_B10G11R11_UFLOAT_PACK32 || (f == VK_FORMAT_R16G16B16A16_SFLOAT && rgba16f_run);
}

bool temporal_cover_due(const Texture* color, uint32_t level, uint32_t layer, uint32_t w, uint32_t h) {
    Cover& c = cover_state();
    std::lock_guard lk(c.mu);
    if (!color || !color->image || !w || !h) return cover_tell(c, "no scene target"), false;
    if (!temporal_scene_format(color->format) || color->type != VK_IMAGE_TYPE_2D || color->samples != VK_SAMPLE_COUNT_1_BIT ||
        level >= color->levels || layer >= color->layers || std::max(1u, color->width >> level) != w || std::max(1u, color->height >> level) != h)
        return cover_tell(c, "the scene's target is not a supported plain scene image"), false;
    if (!(color->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) || !(color->usage & VK_IMAGE_USAGE_SAMPLED_BIT))
        return cover_tell(c, "the scene's target cannot be copied and sampled"), false;
    const uint64_t now = texture_frame_no();
    if (!fgbm_cover_first(c.frame, now)) return false;   // (once a frame, whichever thread records the first selected draw)
    c.frame = now;
    cover_claim(c, now);
    return true;
}

bool temporal_cover_copy(VkCommandBuffer cmd, Texture* color, uint32_t level, uint32_t layer, uint32_t w, uint32_t h) {
    Cover& c = cover_state();
    std::lock_guard lk(c.mu);
    CoverSlot* s = cover_find(c, c.frame);   // (the pair claimed for this frame)
    if (!s) return cover_tell(c, "no pair for the frame"), false;
    s->has_before = s->has_after = false;
    if (!color || !make_image(cmd, s->before, color->format, w, h, VK_IMAGE_USAGE_TRANSFER_DST_BIT))
        return cover_tell(c, "its picture before was not made"), false;
    full_barrier(cmd);   // (the draws before, into the target)
    VkImageCopy r{};
    r.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, layer, 1};
    r.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    r.extent = {w, h, 1};
    vkCmdCopyImage(cmd, color->image, VK_IMAGE_LAYOUT_GENERAL, s->before.image, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    s->scene = color, s->level = level, s->layer = layer, s->width = w, s->height = h, s->id = color->id, s->noted = texture_destroyed_count();
    s->has_before = true, ++c.copies;
    return true;
}

void temporal_cover_selected(const Texture* color, uint32_t level, uint32_t layer) {
    Cover& c = cover_state();
    if (c.run_open.load(std::memory_order_relaxed)) return;
    std::lock_guard lk(c.mu);
    const CoverSlot* s = cover_find(c, c.frame);
    if (s && s->has_before && s->scene == color && s->level == level && s->layer == layer && c.frame == texture_frame_no())
        c.run_open.store(true, std::memory_order_relaxed);
}

bool temporal_cover_run_end(const Texture* color, uint32_t level, uint32_t layer) {
    Cover& c = cover_state();
    if (!c.run_open.load(std::memory_order_relaxed)) return false;
    std::lock_guard lk(c.mu);
    const CoverSlot* s = cover_find(c, c.frame);
    if (!s || s->scene != color || s->level != level || s->layer != layer) return false;   // (another target's draw: the run goes on)
    c.run_open.store(false, std::memory_order_relaxed);
    return c.frame == texture_frame_no();
}

bool temporal_cover_after_copy(VkCommandBuffer cmd) {
    Cover& c = cover_state();
    std::lock_guard lk(c.mu);
    CoverSlot* s = cover_find(c, c.frame);
    if (!s || !s->has_before || !s->scene || c.frame != texture_frame_no()) return false;
    if (!cover_copy_after(cmd, c, s)) return false;
    ++c.afters;
    return true;
}

void temporal_note_scene_draw(const Texture* color0, uint32_t width, uint32_t height, Texture* depth, uint64_t camera,
                              uint64_t camera_size) {
    // (only a size the gameplay upscale's output can come from: 1 to 3 times smaller. A smaller target with a camera (the
    // pause screen's model views, a reflection) is never the scene; one this size that is not either is left by the checks
    // below: the format, the camera's own size and perspective, the largest in the frame, and the upscale's input)
    // ((Triforce, 11-23) Evil HD's ambient occlusion with no upscaler: the upscale's output is never seen, so any size; the
    // largest of the frame with its own camera still wins below)
    // ((Triforce VR) nor while the headset's eyes read the depth: the scene's size then, as for an upscaler)
    const bool xr_depth = vk_xr_depth_wanted();
    const bool ao_only = evil_hd_now() && !temporal_wanted() && !pre_wanted(ur::GAME) && !xr_depth;
    if (!color0 || !depth || !camera || camera_size < 0x230) return;
    // ((Triforce) a ReShade preset that reads the depth (reshade/fx_runtime.cpp), whatever the Upscaler: the scene by the same
    // checks, at a size its picture can come from (that picture's, as the preset last ran on it). Without one, as before)
    const bool fx = reshade::depth_requested.load(std::memory_order_relaxed) &&
                    dlss_checks::scene_size_fits(width, height, st().reshade_w.load(std::memory_order_relaxed),
                                                 st().reshade_h.load(std::memory_order_relaxed));
    if (!temporal_scene_size(width, height) && !fx && !ao_only) return;
    // (AMD FSR 3.1 before the bloom keeps the camera here too: the point is found from the scene's target; and while Evil HD
    // is on: its ambient occlusion reads the depth, vk_aa.cpp ao_after)
    const bool own = (temporal_wanted() || pre_wanted(ur::GAME) || evil_hd_now() || xr_depth) &&
                     (!fx || ao_only || temporal_scene_size(width, height));
    if (!temporal_scene_format(color0->format) || !(own || fx)) return;
    State& s = st();
    std::lock_guard lk(s.mu);
    const uint64_t now = texture_frame_no();
    // (the largest one of the frame wins)
    const bool own_take = own && !(s.cam.valid && s.cam.frame == now && (uint64_t)width * height <= (uint64_t)s.cam.width * s.cam.height);
    const ReshadeDepth& fd = s.reshade_depth;
    const bool fx_take = fx && !(fd.texture && fd.frame == now && (uint64_t)width * height <= (uint64_t)fd.width * fd.height);
    if (!own_take && !fx_take) return;
    float c[0x230 / 4];
    if (!memory_read_as_submitted(camera, c, sizeof c)) return;
    // (the target's size at 0x120; the projection at 0x70, its w row (0, 0, -1, 0) at 0xa0)
    if (c[0x120 / 4] != (float)width || c[0x124 / 4] != (float)height || c[0xa0 / 4] != 0.0f || c[0xa4 / 4] != 0.0f ||
        c[0xa8 / 4] != -1.0f || c[0xac / 4] != 0.0f)
        return;
    if (fx_take) s.reshade_depth = {depth, width, height, depth->id, texture_destroyed_count(), now};
    if (!own_take) return;
    Camera& k = s.cam;
    std::memcpy(k.current, c + 0x30 / 4, sizeof k.current);
    std::memcpy(k.view, c, sizeof k.view), std::memcpy(k.proj, c + 0x70 / 4, sizeof k.proj);
    // (the offset sead's projection gave the frustum, in its third column: 2 * offset, which moves the picture by -that)
    k.jitter[0] = -c[0x78 / 4], k.jitter[1] = -c[0x88 / 4];
    // (its planes and field of view, from the projection at 0x70: P[1][1] at 0x84, P[2][2] and P[2][3] at 0x98 and 0x9c)
    camera_planes(k);
    k.width = width, k.height = height, k.format = color0->format, k.color = color0, k.depth = depth, k.frame = now;
    k.color_id = color0->id, k.depth_id = depth->id, k.noted = texture_destroyed_count();
    k.valid = true;
    upscale_lod_scene(width, height);   // ((Triforce, S8) this frame's scene size for the texture LOD bias: vk_draw.cpp)
    if (vk_xr_depth_wanted()) vk_xr_note_projection(k.proj, host->depth_minus_w());   // (Triforce VR: the depth's planes)
}

bool temporal_xr_scene(const Texture* out, uint32_t level, float view[12], VkImageView* depth, uint32_t* w, uint32_t* h) {
    if (out) note_output(out, level);
    State& s = st();
    std::lock_guard lk(s.mu);
    const Camera& k = s.cam;
    if (!k.valid || texture_frame_no() - k.frame > 1 || !there_still(k) || !k.depth || !(k.depth->usage & VK_IMAGE_USAGE_SAMPLED_BIT) ||
        k.depth->samples != VK_SAMPLE_COUNT_1_BIT || !(k.depth->aspect & VK_IMAGE_ASPECT_DEPTH_BIT))
        return false;
    std::memcpy(view, k.view, sizeof k.view);
    *depth = depth_view(k.depth), *w = k.depth->width, *h = k.depth->height;
    return *depth != VK_NULL_HANDLE;
}

/// ((Triforce) reshade/fx_runtime.cpp) The scene's depth for a ReShade preset that reads it, as a depth-only view: this frame's
/// (or the one before's: a present between replay batches moves the frame on), still there, single-sampled, sampleable and of
/// the picture's shape. Null otherwise: the preset then does not run that frame. Says why once per reason
VkImageView temporal_reshade_depth(uint32_t width, uint32_t height, Texture** texture) {
    State& s = st();
    s.reshade_w.store(width, std::memory_order_relaxed), s.reshade_h.store(height, std::memory_order_relaxed);
    std::lock_guard lk(s.mu);
    const ReshadeDepth& scene = s.reshade_depth;
    static const char* previous = nullptr;
    const auto missing = [](const char* reason) -> VkImageView {
        if (reason != previous) previous = reason, logf("vk: ReShade: waiting for the gameplay depth (%s)", reason);
        return VK_NULL_HANDLE;
    };
    if (!scene.texture || texture_frame_no() - scene.frame > 1) return missing("no scene this frame");
    if (!there_still(scene.id, scene.noted)) return missing("its depth target went");
    Texture* depth = scene.texture;
    if (!depth->image || !(depth->usage & VK_IMAGE_USAGE_SAMPLED_BIT) || !(depth->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ||
        depth->samples != VK_SAMPLE_COUNT_1_BIT || depth->width != scene.width || depth->height != scene.height)
        return missing("its depth target cannot be sampled");
    if (!dlss_checks::scene_size_fits(scene.width, scene.height, width, height) ||
        std::abs(double(scene.width) / width - double(scene.height) / height) > 0.02)
        return missing("the depth does not cover the picture");
    const VkImageView view = depth_view(depth);
    if (!view) return missing("no depth-only view");
    depth->last_frame = texture_frame_no();
    depth->last_value = std::max(depth->last_value, vk_retirement_value());
    if (texture) *texture = depth;
    return view;
}

namespace {
std::atomic<uint64_t> sun_frame{0};          // (the frame the sun was last read in; 0 never)
std::atomic<uint32_t> sun_bits[3] = {0, 0, 0};   // (its direction, as float bits)
}  // namespace
void temporal_note_cascade(uint64_t camera, uint64_t camera_size, uint32_t width, uint32_t layer) {
    // (once a frame: the light's view is the same for every cascade draw of a frame)
    const uint64_t now = texture_frame_no();
    if (!camera || camera_size < 0x70 || sun_frame.load(std::memory_order_relaxed) == now) return;
    float c[28];
    if (!memory_read_as_submitted(camera, c, sizeof c)) return;
    // (a rotation: three rows of length 1, at right angles; else not the light's view, as the full-screen draws' blocks are)
    const auto dot3 = [&](int i, int j) { return c[i * 4] * c[j * 4] + c[i * 4 + 1] * c[j * 4 + 1] + c[i * 4 + 2] * c[j * 4 + 2]; };
    for (int i = 0; i < 3; i++)
        if (std::fabs(dot3(i, i) - 1.0f) > 0.01f) return;
    if (std::fabs(dot3(0, 1)) > 0.01f || std::fabs(dot3(0, 2)) > 0.01f || std::fabs(dot3(1, 2)) > 0.01f) return;
    // (and the light's projection after it (rows 3 to 6) an orthographic one, its last row (0, 0, 0, 1): the sun's, a
    // direction; a lantern's or a spotlight's shadow map is a perspective one, (0, 0, -1, 0) there, and is not the sun)
    if (c[24] != 0.0f || c[25] != 0.0f || c[26] != 0.0f || c[27] != 1.0f) return;
    for (int k = 0; k < 3; k++) { uint32_t u; memcpy(&u, &c[8 + k], 4); sun_bits[k].store(u, std::memory_order_relaxed); }
    const uint64_t was = sun_frame.exchange(now, std::memory_order_relaxed);
    static std::atomic<int> told{0};
    if (!was || (told.load(std::memory_order_relaxed) < 40 && now % 600 == 0)) {
        told.fetch_add(1, std::memory_order_relaxed);
        logf("vk: Evil HD: the sun's direction (%.3f, %.3f, %.3f) from the shadow cascades (%u, layer %u, frame %llu)", (double)c[8],
             (double)c[9], (double)c[10], width, layer, (unsigned long long)now);
    }
}

bool temporal_ao_camera(uint32_t width, uint32_t height, TemporalAoCamera* out) {
    State& s = st();
    std::lock_guard lk(s.mu);
    const Camera cam = s.cam;
    // (this frame's camera or the last one's: the parallel replay can record the composition before the scene's draws are told)
    if (!cam.depth || !cam.frame || texture_frame_no() - cam.frame > 1 || !there_still(cam)) return false;
    if (cam.width != width || cam.height != height || cam.depth->width != width || cam.depth->height != height ||
        !(cam.depth->usage & VK_IMAGE_USAGE_SAMPLED_BIT) || cam.depth->samples != VK_SAMPLE_COUNT_1_BIT ||
        !(cam.depth->aspect & VK_IMAGE_ASPECT_DEPTH_BIT))
        return false;
    fsr3_math::Camera c;
    if (!fsr3_math::camera_from_projection(cam.proj, c)) return false;
    const VkImageView v = depth_view(cam.depth);
    if (!v) return false;
    out->depth = v;
    out->depth_texture = cam.depth;   // ((Triforce, 12-05) read-only while sampled: vk_aa.cpp ao_after)
    // (camera_from_projection gives the factors for FSR's reversed copy when the game's runs the other way: undone here, the
    // shader flipping d instead)
    out->a = c.device_to_view_depth[0], out->b = c.device_to_view_depth[1], out->flip = c.flip_depth;
    out->inv_p00 = c.device_to_view_depth[2], out->inv_p11 = c.device_to_view_depth[3];
    out->near_z = c.near_plane, out->far_z = c.far_plane;
    memcpy(out->view, cam.view, sizeof out->view), memcpy(out->proj, cam.proj, sizeof out->proj);
    const uint64_t seen = sun_frame.load(std::memory_order_relaxed);
    // (the game redraws its sun shadows only now and then where nothing moves: the direction kept for 30 s, it turns slowly)
    out->sun_ok = seen && texture_frame_no() - seen < 1800;
    for (int k = 0; k < 3; k++) { const uint32_t u = sun_bits[k].load(std::memory_order_relaxed); memcpy(&out->sun[k], &u, 4); }
    return true;
}

namespace {
/// ((Triforce, 12-05) RX_VK_FG_NATIVE_OWN_MOTION, read once, said once: whether frame generation's motion has what moves by
/// itself drawn in with the game's own upscale (temporal_fg_motion: no engine of the chain, no FSR 3.1 upscaling). On unless set
/// to 0; RX_VK_FG_OWN_MOTION=0 (the camera's alone for every generator) turns it off too, as the redraws are let go then
/// (vk_fsr3.cpp fsr3_upscale) and the stored positions would be work for nothing
bool fg_native_own_switch() {
    static const bool on = [] {
        const char* native_own = getenv("RX_VK_FG_NATIVE_OWN_MOTION");
        const bool v = fg_motion::native(native_own, getenv("RX_VK_FG_OWN_MOTION"));
        logf("vk: frame generation's motion with the game's own upscale: %s",
             v ? "the scene's draws store their positions and what moves by itself is drawn into it (RX_VK_FG_NATIVE_OWN_MOTION=0: "
                 "the camera's alone, as before)"
               : fg_motion::camera_alone(native_own) ? "the camera's alone (RX_VK_FG_NATIVE_OWN_MOTION=0)"
                                                     : "the camera's alone (RX_VK_FG_OWN_MOTION=0)");
        return v;
    }();
    return on;
}
}  // namespace

bool temporal_scene_size(uint32_t width, uint32_t height) {
    const State& s = st();
    // ((Triforce, FSR3-03) or, while AMD FSR 3.1 upscales, the scene its own inputs take (vk_fsr3_inputs.cpp scene_size): in
    // place of the upscale's dispatch only FSR 3.1's inputs see the output, so the chain's stays unknown, and no draw of
    // the scene would store its positions for FSR's motion)
    // ((Triforce, 12-05) or, with the game's own upscale and FSR 3.1's frame interpolation or NGX's frame generation asked
    // (temporal_fg_motion), the scene FSR's inputs take too: the owner's smear of Link and everyone in the made frames at full
    // size (2560x1440 from 2560x1440, no upscaler). The chain's output is never noted then (temporal_upscale returns at once
    // with no engine), so no draw of the scene stored its positions and no skinned draw was taken: frame generation had the
    // camera's motion alone at any Render resolution with the game's upscale, though fsr3_upscale asked for the redraws
    // since 11-24. RX_VK_FG_NATIVE_OWN_MOTION=0: as before)
    return dlss_checks::scene_size_fits(width, height, s.out_w.load(std::memory_order_relaxed),
                                        s.out_h.load(std::memory_order_relaxed)) ||
           (fsr3_wanted() && fsr3_inputs::scene_size(width, height)) ||
           (fsr3_inputs::scene_size(width, height) && temporal_fg_motion() && fg_native_own_switch());
}

MkwVkJitter temporal_jitter_sample() {
    // (RX_VK_DLSS_JITTER=0: none. None too once no engine has drawn for a while: the camera as the game has it)
    static const bool off = env_switch("RX_VK_DLSS_JITTER") == 0;
    State& s = st();
    const int mode = temporal_mode();
    if (off || mode == ur::GAME) return {};
    const uint64_t last = s.last_frame.load(std::memory_order_relaxed);
    if (s.engines[slot_index(mode)].failed.load(std::memory_order_relaxed) || !last || texture_frame_no() - last > 30)
        return {};
    return s.jitter.read(texture_frame_no());
}

uint32_t temporal_jitter_size(int axis) {
    const MkwVkJitter sample = temporal_jitter_sample();
    return axis == 2 ? sample.phases : axis ? sample.height : sample.width;
}

int temporal_status(char* b, size_t n) {
    State& s = st();
    const uint64_t last = s.last_frame.load(std::memory_order_relaxed);
    const int mode = temporal_mode();
    if (mode == ur::GAME || !last || texture_frame_no() - last > 30) return 0;
    std::lock_guard lk(s.mu);
    const Engine& k = engine_of(mode);
    if (k.failed || !k.e) return 0;
    // (the chain's own video memory: the images and buffers it made here, and what the engine says it holds, when it says)
    uint64_t own = 0;
    for (const Image* im : {&s.color, &s.depth, &s.motion, &s.output, &s.sharp, &s.base, &s.merged})
        if (im->image) own += allocation_size(im->memory);
    for (const auto& pb : s.pose_buffers)
        if (pb.buffer) own += allocation_size(pb.memory);
    for (const auto& u : s.uploads)
        if (u.buffer) own += allocation_size(u.memory);
    for (const auto& b : s.capture_buffers)
        if (b.buffer) own += allocation_size(b.memory);
    const uint64_t engine = k.e->memory();
    const uint64_t draws = s.actor_draws - s.status_draws, frames = s.actor_frames - s.status_frames;
    char feature[48] = "";
    if (engine) snprintf(feature, sizeof feature, ", its own %llu MB", (unsigned long long)(engine >> 20));
    char passed[64] = "";
    if (s.status_passed) snprintf(passed, sizeof passed, ", %llu left to the game's network", (unsigned long long)s.status_passed);
    // (capture motion: the draws that stored positions, a frame, and the most a frame's took)
    char stored[96] = "";
    if (motion_mode() == kMotionCapture && frames)
        snprintf(stored, sizeof stored, " of %llu stored a frame (%llu vertices, %.1f MB at most; %llu with another jitter)",
                 (unsigned long long)(s.capture_draws / frames), (unsigned long long)(s.capture_slots / frames),
                 s.capture_bytes_peak / 1048576.0, (unsigned long long)(s.capture_unjittered / frames));
    snprintf(b, n, "; %s: %llu frames drawn%s, %llu made, jitter %+.3f %+.3f px%s, %s motion %llu draws%s in %llu "
             "frames (%.3f ms CPU a frame), its images %llu MB%s",
             name_of(mode), (unsigned long long)s.status_drawn, passed, (unsigned long long)s.engines_made,
             s.status_jitter[0], s.status_jitter[1], s.status_motion ? "" : " (no motion)",
             motion_mode() == kMotionCapture ? "captured" : "actor", (unsigned long long)draws, stored,
             (unsigned long long)frames, frames ? s.actor_ns / 1e6 / (double)frames : 0.0, (unsigned long long)(own >> 20), feature);
    s.status_draws = s.actor_draws, s.status_frames = s.actor_frames, s.actor_ns = 0, s.status_drawn = s.status_passed = 0;
    s.capture_draws = s.capture_slots = s.capture_bytes_peak = s.capture_unjittered = 0;
    return mode;
}

void temporal_idle() {
    State& s = st();
    // ((Triforce) AMD FSR 3.1's own images and its inputs', which it lets go the same way (vk_fsr3.cpp). The picture of its
    // the chain kept from before the bloom goes with them)
    if (fsr3_idle()) {
        std::lock_guard lk(s.mu);
        s.pre_pending = false, s.pre_picture = {};
    }
    // ((Triforce) DLSS 5 (vk_dlss.cpp dlss_nr_idle): a check the menu asked for, and what it made let go once no upscaler it
    // runs over has drawn for 120 frames. Off with nothing of it made: one load, as before)
    const bool closing = dlss_nr_closing();
    const bool nr = dlss_nr_pending() || dlss_nr_active() || s.nr_freeing.load(std::memory_order_relaxed) || closing;
    if (!s.holding.load(std::memory_order_relaxed) && !nr) return;
    std::lock_guard lk(s.mu);
    if (nr) dlss_nr_idle();
    if (closing) {   // (the exit, vk_dlss.cpp dlss_nr_close: what DLSS 5 and NGX's DLSS frame generation let go freed once its frames
                     // are done, also with no upscale now)
        dlss_fg_let_go();
        free_dead(false);
        return;
    }
    if (!s.holding.load(std::memory_order_relaxed)) {   // (the chain holds nothing: what DLSS 5 let go freed once its frames are done)
        free_dead(false);
        s.nr_freeing = !s.dead.empty();
        return;
    }
    const uint64_t now = texture_frame_no();
    if (now - s.asked <= 120) return;   // (in use, or off for under 120 frames (2 s): kept, a row stepped through comes back at once)
    // (hookshot, a stutter: kept too while DLSS or FSR 4 is still the Upscaler's choice. Each area change's loading screen has no
    // gameplay upscale for 2 s and more, and DLSS's feature let go then was made again at the next area's first frame: 44-78 ms
    // of the replay thread at every area entry (12 times in a 15-minute walk, 2026-11-10, #1520). Let go once the row leaves them.
    // RX_VK_DLSS_IDLE_RELEASE=1: let go after 120 frames unused, as before)
    static const bool release_idle = getenv("RX_VK_DLSS_IDLE_RELEASE") && atoi(getenv("RX_VK_DLSS_IDLE_RELEASE")) != 0;
    if (!release_idle && temporal_wanted()) return;
    if (s.drawing) {
        logf("vk: %s: not used for 120 frames (the last at frame %llu, now %llu): what it made and its images let go; "
             "the next upscale with it makes them again", s.drawing->name, (unsigned long long)s.asked, (unsigned long long)now);
        s.drawing->release();
        s.drawing = nullptr;
    }
    drop_all();
    s.last_frame = 0;   // (a new history when it comes back)
    free_dead(false);
    s.holding = !s.dead.empty();
}

// ((Triforce) the place of the skinned draw being recorded on this thread, for its stored positions (temporal_capture_draw
// takes it for the same draw, which vk_draw.cpp describes after skin_check): pair_copies)
struct SkinPlace {
    bool ok = false;
    uint64_t stream_pos = 0, vbuf = 0, program = 0;
    int count = 0;
    float place[3]{};
};
static thread_local SkinPlace skin_place;

/// (Triforce) The stored positions' motion: a skinned draw's place read as the draw was submitted (its origin at the object's
/// 0x40 and the bones its vertices use), for its stored draw to pair with its model's copies by (pair_copies)
static void note_skinned_place(const SkinnedDraw& k) {
    skin_place.ok = false;
    if (!place_pairing() || !temporal_capture_wanted()) return;
    if (!k.depth || !k.bones || k.bones_size < 48 || !k.object || k.object_size < 0x4c) return;
    State& s = st();
    uint32_t nbones = 0;
    {
        std::lock_guard lk(s.mu);
        const uint64_t model = dlss_actor::key(k.vbuf, k.ibuf, k.count, k.base_vertex, k.program, 0);
        uint32_t used;
        if (auto* mb = s.model_bones.find(model)) used = mb->second;
        else {
            if (s.model_bones.size() > 4096) s.model_bones.clear();
            s.model_bones[model] = used = bones_used(k);
        }
        nbones = (uint32_t)std::min<uint64_t>(used, std::min<uint64_t>(k.bones_size / 48, 280));
    }
    if (!nbones) return;
    thread_local std::vector<uint8_t> bones;
    bones.resize((size_t)nbones * 48);
    uint8_t origin[12];
    if (!memory_read_as_submitted(k.object + 0x40, origin, sizeof origin) ||
        !memory_read_as_submitted(k.bones, bones.data(), bones.size()))
        return;
    dlss_actor::place_of(origin, bones.data(), nbones, skin_place.place);
    skin_place.stream_pos = k.stream_pos, skin_place.vbuf = k.vbuf, skin_place.program = k.program, skin_place.count = k.count;
    skin_place.ok = true;
}

const char* temporal_note_skinned_draw(const SkinnedDraw& k) {
    if (motion_mode() == kMotionCapture) {
        note_skinned_place(k);
        return "its stored positions are drawn instead";
    }
    if (motion_mode() != kMotionBones || !temporal_motion_wanted()) return "actor motion off";
    if (!k.depth || !k.bones || k.bones_size < 48 || !k.object || k.object_size < 0x4c) return "no object buffer";
    State& s = st();
    std::lock_guard lk(s.mu);
    if (s.skins.size() >= 512) s.skins.clear();   // (no upscale for a while: what was kept is stale)
    struct Timed {
        State& s;
        std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
        ~Timed() { s.actor_ns += (std::chrono::steady_clock::now() - t0).count(); }
    } timed{s};
    State::Skin d;
    d.k = k;
    const uint64_t model = dlss_actor::key(k.vbuf, k.ibuf, k.count, k.base_vertex, k.program, 0);
    // (only the bones its vertices use are taken: a palette holds up to 280, a model uses a few dozen)
    uint32_t used;
    if (auto* mb = s.model_bones.find(model)) used = mb->second;
    else {
        if (s.model_bones.size() > 4096) s.model_bones.clear();
        s.model_bones[model] = used = bones_used(k);
    }
    d.nbones = (uint32_t)std::min<uint64_t>(used, std::min<uint64_t>(k.bones_size / 48, 280));
    if (!d.nbones) return "its vertices use no bone (or its buffers could not be read)";
    // (its pose now, as the game submitted the draw: by the upscale the game may have written the next frame's there)
    // (and the camera it was drawn with: its view and projection, which the redraw uses for this frame's position)
    d.pose.assign(dlss_actor::kPoseHead + (size_t)d.nbones * 48, 0);
    if (!memory_read_as_submitted(k.object + 0x40, d.pose.data(), 12) ||
        !memory_read_as_submitted(k.bones, d.pose.data() + dlss_actor::kPoseHead, (uint64_t)d.nbones * 48))
        d.pose.clear();   // (copied on the GPU at the upscale, as before)
    else if (!k.camera || k.camera_size < 0xb0 || !memory_read_as_submitted(k.camera, d.pose.data() + 16, 48) ||
             !memory_read_as_submitted(k.camera + 0x70, d.pose.data() + 64, 64))
        d.pose.clear();
    int nth = 0;   // (the same model drawn twice in a frame: the n-th draw of it is the n-th the frame before)
    for (const auto& o : s.skins) nth += dlss_actor::same_model(o.key, model);
    d.key = dlss_actor::key(k.vbuf, k.ibuf, k.count, k.base_vertex, k.program, nth);
    s.skins.push_back(std::move(d));
    return nullptr;
}

// ((Triforce, FSR3-03) AMD FSR 3.1 too, which is no engine of the chain (temporal_mode() is GAME while it upscales): its
// inputs get the same redraws, temporal_fsr3_motion and pre_fsr3. Before, no draw stored its positions while FSR 3.1 drew,
// and what moves by itself had the camera's motion there: Link, the others and what the game moves trailed)
bool temporal_motion_wanted() { return temporal_wanted() || fsr3_wanted() || temporal_fg_motion(); }
// ((Triforce) 11-24) And AMD FSR 3.1's frame interpolation (the Frame generation by row) with no engine drawing and no FSR 3.1
// upscaling: its inputs are made at the gameplay upscale's dispatch all the same (vk_fsr3.cpp fsr3_upscale), and the same
// redraws give what moves by itself its own motion there. Before, it had the camera's motion alone with the game's own upscaler
// ((Triforce, 12-05) and it still had: no draw of the scene was of a scene size then, temporal_scene_size, so the redraws had
// nothing to draw. The line "AMD FSR 3.1's frame interpolation has what moves by itself in its motion" never came)
bool temporal_fg_motion() {   // ((Triforce) 12-02: or NVIDIA DLSS frame generation through NGX, which takes the same motion)
    // ((Triforce, 12-05) and AMD FSR 4's frame generation, which reads the same inputs (vk_fsr4.h fsr4fg): at the game's own upscale
    // it had the camera's motion alone, and Link and the others smeared in its made frames as in FSR 3.1's before b675ed6a0)
    return temporal_mode() == ur::GAME && !fsr3_wanted() &&
           (fsr3fi::frames_wanted() != 0 || framegen_ngx_makes() || fsr4fg::frames_wanted());
}
bool temporal_capture_wanted() { return motion_mode() == kMotionCapture && temporal_motion_wanted(); }

void temporal_capture_draw(const CaptureDraw& k, CaptureSlot* out) {
    *out = {};
    // ((Triforce) the place its skinned draw had, when this is that draw: note_skinned_place)
    const bool placed = skin_place.ok && skin_place.stream_pos == k.stream_pos && skin_place.vbuf == k.vbuf &&
                        skin_place.program == k.program && skin_place.count == k.count;
    skin_place.ok = false;
    if ((!k.depth && !k.ui) || k.count <= 0 || !temporal_capture_wanted()) return;
    State& s = st();
    std::lock_guard lk(s.mu);
    struct Timed {
        State& s;
        std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
        ~Timed() { s.actor_ns += (std::chrono::steady_clock::now() - t0).count(); }
    } timed{s};
    if (s.capture_ok < 0) {   // (the stores are by device address)
        VkPhysicalDeviceFeatures2 f{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        vkGetPhysicalDeviceFeatures2(dev.physical, &f);
        // (and stores from a vertex stage: every desktop GPU has them, and the device is made with all it has)
        s.capture_ok = dev.vk12.bufferDeviceAddress && f.features.shaderInt64 && dev.features.vertexPipelineStoresAndAtomics;
        if (!s.capture_ok) logf("vk: upscaler: no stores from vertex shaders by address on this GPU: the camera's motion alone");
    }
    if (!s.capture_ok) return;
    // (a frame went by without an upscale taking them (a loading screen, a menu over the scene): what was kept is stale, its
    // buffer given out again. Left to pile up, the buffer ran out there, and was made twice as large for nothing)
    const uint64_t frame = texture_frame_no();
    if (fgbm_capture_stale(frame, s.capture_frame, s.captured.size())) {
        s.captured.clear(), s.captured_models.clear(), s.blended_models.clear(), s.capture_first.clear(), s.multi_now.clear(), s.multi_before.clear();
        s.capture_used = 0, s.capture_full = false;
    }
    if (s.captured.empty()) s.capture_frame = frame;
    // (an indexed draw's vertices: from its least index to its greatest, read once for its index buffer)
    uint32_t lo = 0, hi = 0;
    if (k.itype != dlss_actor::kNoIndices) {
        if (k.itype < 0 || k.itype > 2 || k.count > (1 << 24)) return;
        const uint64_t at = dlss_actor::key(k.ibuf, (uint64_t)k.itype, k.count, k.restart ? 1 : 0, 0, 0);
        State::IndexRange r;
        if (auto* it = s.index_ranges.find(at)) {
            r = it->second;
        } else {
            if (s.index_ranges.size() > 65536) s.index_ranges.clear();
            std::vector<uint8_t> idx((size_t)k.count << k.itype);
            if (memory_read_as_submitted(k.ibuf, idx.data(), idx.size()))
                r.ok = dlss_actor::index_range(idx.data(), k.count, k.itype, k.restart, &r.lo, &r.hi);
            s.index_ranges[at] = r;
        }
        if (!r.ok) return;
        lo = r.lo, hi = r.hi;
    }
    uint32_t first = 0, n = 0;
    if (!dlss_actor::capture_span(k.itype, k.count, k.base_vertex, lo, hi, kCaptureMostSlots, &first, &n)) return;
    // (this frame's buffer: RX_VK_DLSS_POSITIONS_MB, 32 MB (two million vertices) at first; more when a frame ran out)
    if (!s.capture_want) {
        const int mb = env_switch("RX_VK_DLSS_POSITIONS_MB");
        s.capture_want = std::min<uint64_t>((uint64_t)(mb > 0 ? mb : 32) << 20, kCaptureMost);
    }
    State::CaptureBuffer& b = s.capture_buffers[s.capture_at];
    if (!b.buffer) {
        if (!create_device_buffer(s.capture_want, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                                  VK_BUFFER_USAGE_TRANSFER_SRC_BIT,   // (RX_VK_DLSS_PROBE copies from it)
                                  b.buffer, b.memory)) {
            b = {};
            s.capture_full = true;
            return;
        }
        b.size = s.capture_want;
        b.address = device_address({b.buffer, 0, b.size, 0});
        if (!b.address) {
            destroy_buffer(b.buffer, b.memory);
            b = {};
            s.capture_ok = 0;
            return;
        }
    }
    // ((Triforce) RX_VK_FG_BLENDED_MOTION) the copies of an instanced draw (the arrows' four): one area, n slots a copy, one record
    // each. A span or an area the push word cannot hold (fgbm_word_pack's) is not captured: the draw then stores nothing
    const int copies = k.blended && k.instances >= 2 && k.instances <= 8 ? k.instances : 1;
    if (copies > 1 && (n > FGBM_WORD_SPAN_MAX || (uint64_t)n * copies > kCaptureMostSlots)) return;
    const uint64_t bytes = (uint64_t)n * copies * 16;
    if (copies > 1 && (b.address + b.size) >> 48) return;
    if (s.capture_used + bytes > b.size) {
        s.capture_full = true;
        return;
    }
    // (its name across frames: as the actor motion's, the n-th draw of a model this frame the n-th the frame before)
    const uint64_t model = dlss_actor::key(k.vbuf, k.ibuf, k.count, k.base_vertex, k.program, 0);
    const int nth = k.blended ? s.blended_models.next(model >> 8) : s.captured_models.next(model >> 8);
    State::Captured c;
    c.k = k, c.key = dlss_actor::key(k.vbuf, k.ibuf, k.count, k.base_vertex, k.program, nth);
    c.frame = frame;
    c.address = b.address + s.capture_used, c.first = first, c.count = n;
    if (placed) {
        c.placed = true;
        for (int a = 0; a < 3; a++) c.place[a] = skin_place.place[a];
    }
    // ((Triforce) a draw without a skin: its object's place (buffer 4: a 3x4 row-major world matrix, the translation at +0x0c,
    // +0x1c, +0x2c; dlss_actor::object_place; the skinned draws' origin at 0x40 is not it), the place of one of the
    // copies of its model (capture_motion decides which are). Read only for a model that has copies: its 2nd or later draw, or
    // its 1st when it had a 2nd the frame before; its 1st otherwise is read when its 2nd shows up. Read as submitted; not
    // readable or not a world matrix: none, and its copies then go by unsure_copies as before)
    if (!placed && !k.ui && !k.blended && place_pairing() && !copy_order()) {
        const auto read_origin = [](State::Captured& d) {
            float m[12], o[3];
            if (d.k.object && d.k.object_size >= 0x30 && memory_read_as_submitted(d.k.object, m, sizeof m) &&
                dlss_actor::object_place(m, o)) {
                d.origin_ok = true;
                for (int a = 0; a < 3; a++) d.origin[a] = o[a];
            }
        };
        const uint64_t group = c.key >> 8;
        if (nth == 0) {
            s.capture_first[group] = s.captured.size();   // (c's place in captured, pushed below)
            if (s.multi_before.find(group)) read_origin(c);
        } else {
            s.multi_now[group] = 1;
            read_origin(c);
            const auto* first = nth == 1 ? s.capture_first.find(group) : nullptr;
            if (first && first->second < s.captured.size()) {
                State::Captured& f = s.captured[first->second];
                if (f.key >> 8 == group && !f.placed && !f.origin_ok) read_origin(f);
            }
        }
    }
    // (the jitter of the camera it is drawn with, as submitted: read again when the address or the captures' view changes)
    if (k.camera && k.camera_size >= 0xb0) {
        const uint64_t view = memory_capture_view();
        if (k.camera != s.capture_camera || view != s.capture_camera_view) {
            float proj[16];
            s.capture_camera = k.camera, s.capture_camera_view = view;
            s.capture_camera_own = memory_read_as_submitted(k.camera + 0x70, proj, sizeof proj) &&
                                   dlss_actor::camera_jitter(proj, s.capture_camera_jitter);
        }
        c.own = s.capture_camera_own;
        c.jitter[0] = s.capture_camera_jitter[0], c.jitter[1] = s.capture_camera_jitter[1];
    }
    // (each copy's record points at its part of the area, with the pairing key of a draw of its own: the nth of the model, in the
    // copies' order; the redraw reads the positions by vertex index as for any record)
    for (int i = 0; i < copies; i++) {
        State::Captured ci = c;
        ci.address = c.address + (uint64_t)i * n * 16;
        if (copies > 1) {
            ci.k.instances = 1, ci.k.inst = i, ci.k.inst_n = copies;
            if (i) ci.key = dlss_actor::key(k.vbuf, k.ibuf, k.count, k.base_vertex, k.program, s.blended_models.next(model >> 8));
        }
        s.captured.push_back(ci);
    }
    s.capture_used += bytes, s.capture_slots += (uint64_t)n * copies;
    out->address = c.address, out->first = first, out->count = n * copies, out->span = copies > 1 ? n : 0;
}

namespace {
/// (Triforce, RX_VK_CHECKPOINTS) The game's upscale network's program the chain below runs at, for its passes' markers (U, E, O:
/// checkpoint_kinds.h); 0 before the bloom. Four NVIDIA device losses with DLSS on stopped at that network's draw marker, with
/// nothing of the chain after it marked: the GPU could have been in its inputs, the evaluate or its output pass
thread_local uint64_t chain_key = 0;
bool chain(VkCommandBuffer cmd, int mode, Engine& engine, const Camera& cam, const std::vector<State::Captured>& captures,
           VkImageView in_view, uint32_t rw, uint32_t rh, uint32_t ow, uint32_t oh, VkImageView out_view, const Texture* pre,
           VkFormat in_format, VkFormat out_format);

/// The engine before the game's bloom and tone mapping (temporal_pre_point, temporal_pre_tonemap): NVIDIA DLSS and DLAA,
/// AMD FSR 4 and its native anti-aliasing (both engines take linear HDR colour), and AMD FSR 3.1 (vk_fsr3.cpp: its own
/// inputs and passes, the rest of this the same; mode is then the game's own, as for the chain). RX_VK_DLSS_PRE=0: as before, in place of
/// the upscale's dispatch, on the tone mapped picture (the name is DLSS's from before FSR came: it applies to either)
bool pre_wanted(int mode) {
    // (Triforce, 11-13: off until the Upscale before bloom row turns it on; RX_VK_DLSS_PRE=0 or 1 over it. ((11-26) The row as
    // applied, read each time: it was read at the start, and a change took a restart. The engines make their features
    // again for the other kind of colour, as for another size: vk_dlss.cpp's key, temporal_rules plan_context)
    static const int e = env_switch("RX_VK_DLSS_PRE");
    const bool on = e >= 0 ? e != 0 : applied_upscale_pre() != 0;
    return on && (chain_engine(mode) || fsr3_pre_wanted());
}

/// The upscale's dispatch in a frame the engine drew before the bloom: the tone mapped picture into its output, nothing
/// else. From final, the tone mapping draw's own target (linear, before the game's edge anti-aliasing, which the engine
/// has done better); without it from the dispatch's input (that picture's square root after the game's anti-aliasing, as
/// the network samples it), squared. false: the game's own pass runs
bool pre_copy(VkCommandBuffer cmd, Texture* final, Texture* in, VkImageView in_view, Texture* out, VkImageView out_view,
              uint32_t out_level) {
    State& s = st();
    if (final) {
        if (const VkImageView v = depth_view(final)) in = final, in_view = v;
        else final = nullptr;
    }
    if (!in || !in_view || !out || !out_view || !temporal_scene_format(out->format)) return false;
    const bool wide = out->format == VK_FORMAT_R16G16B16A16_SFLOAT;   // (an RGBA16F picture: the pass's -DHDR layout)
    if (!make_pipelines(wide)) return false;
    const uint32_t ow = std::max(1u, out->width >> out_level), oh = std::max(1u, out->height >> out_level);
    struct Disturbed {
        ~Disturbed() { descriptors_disturbed(); }
    } disturbed;
    const int32_t opc[3] = {(int32_t)ow, (int32_t)oh, final ? 1 : 2};
    const VkDescriptorImageInfo info[2] = {
        {in->width == ow && in->height == oh ? s.point : s.linear, in_view, VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, out_view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet w[2]{{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
    w[0].dstBinding = 0, w[0].descriptorCount = 1, w[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w[0].pImageInfo = &info[0];
    w[1].dstBinding = 1, w[1].descriptorCount = 1, w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    w[1].pImageInfo = &info[1];
    full_barrier(cmd);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, wide ? s.out_hdr : s.out);
    vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.out_layout, 0, 2, w);
    vkCmdPushConstants(cmd, s.out_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof opc, opc);
    vkCmdDispatch(cmd, (ow + 7) / 8, (oh + 7) / 8, 1);
    return true;
}
/// The upscale's dispatch, for the engine before the bloom (the chain's lock held): true when the output is written (the
/// tone mapped picture drawn there at its size, or copied there), and the dispatch is left out. In a frame the engine
/// did not draw before the bloom, the point is learnt for the next
bool pre_dispatch(VkCommandBuffer cmd, int mode, Texture* in, VkImageView in_view, Texture* out, VkImageView out_view,
                  uint32_t out_level, bool learn = true) {
    State& s = st();
    if (s.pre_pending) (void)pre_scene_alive(s);
    // (the engine drew before the bloom, and this is the scene's upscale: the tone mapped picture goes to the output as it
    // is, or is there already, drawn at the output's size)
    // (its input is the scene's own texture with the game's formats, the game packing the tone mapped picture back into it;
    // with an RGBA16F picture (local, RenoDX port) it is another texture of the scene's size: known by its size and format)
    if (s.pre_pending && in && s.pre_scene && in->width == s.pre_scene->width && in->height == s.pre_scene->height &&
        temporal_scene_format(in->format)) {
        const bool direct = s.pre_direct && out && out == s.pre_out;
        Texture* final = const_cast<Texture*>(s.pre_final);
        s.pre_pending = false, s.pre_candidate = {}, s.pre_final = nullptr, s.pre_direct = false;
        if (out && !out_level) s.pre_out = out, s.pre_out_id = out->id, s.pre_out_noted = texture_destroyed_count();
        if (out && temporal_scene_format(out->format)) note_output(out, out_level);
        return direct || pre_copy(cmd, final, in, in_view, out, out_view, out_level);
    }
    if (learn && pre_wanted(mode)) {   // (it did not: what the first draw after the scene was, for the next frame)
        if (s.pre_candidate.program && !(s.pre_candidate == s.pre_key)) {
            logf("vk: %s: before the game's bloom and tone mapping from the next frame: the first draw after the scene is "
                 "program %016llx into %ux%u, format %d (frame %llu)", chain_engine(mode) ? name_of(mode) : "AMD FSR 3.1",
                 (unsigned long long)s.pre_candidate.program, s.pre_candidate.width, s.pre_candidate.height,
                 (int)s.pre_candidate.format, (unsigned long long)texture_frame_no());
            s.pre_key = s.pre_candidate;
        }
        s.pre_candidate = {}, s.pre_missed++;
        // (a frame or two without the point, between frames that had it: the tone mapped picture as it is, in place of the
        // engine made again for LDR colour and then again for HDR, a stall each)
        if (s.pre_drawn && ++s.pre_miss_run <= 2 && in && s.cam.valid && in->width == s.cam.width) {
            s.cam.valid = false, s.skins.clear();
            cover_take(cmd);
            (void)take_captures();
            if (out && temporal_scene_format(out->format)) note_output(out, out_level);
            if (pre_copy(cmd, nullptr, in, in_view, out, out_view, out_level)) return true;
        }
    }
    return false;
}

/// ((Triforce, FSR3-03) AMD FSR 3.1's inputs just made (f, vk_fsr3_inputs.cpp): what moves by itself drawn into their motion
/// over the camera's, as chain() draws it into its own for its engines: this frame's draws that stored their positions
/// (captures, taken by the caller once), or the skinned ones from their bones (RX_VK_DLSS_ACTORS=bones), from f's camera,
/// the history being the frame FSR's inputs were made before (f.own.last). RX_VK_DLSS_DEBUG=motion (or actors) and
/// =characters show the motion, or the draws' own, in FSR's colour as for the chain's engines. With the chain's lock held.
/// Returns the draws drawn again
int fsr3_motion(VkCommandBuffer cmd, const fsr3_inputs::Frame& f, const std::vector<State::Captured>& captures) {
    State& s = st();
    const fsr3_inputs::Frame::Own& o = f.own;
    if (!o.depth || !f.motion || !f.color || !f.depth || !f.width || !f.height) return 0;
    if (!make_pipelines(false)) return 0;   // (the samplers the redraws sample the scene's depth with; the debug view's pass)
    const VkImageView dview = depth_view(o.depth);
    if (!dview) return 0;
    Camera cam;
    std::memcpy(cam.current, o.current, sizeof cam.current);
    std::memcpy(cam.view, f.view, sizeof cam.view), std::memcpy(cam.proj, o.projection, sizeof cam.proj);
    cam.jitter[0] = o.jitter[0], cam.jitter[1] = o.jitter[1];
    camera_planes(cam);
    cam.width = f.width, cam.height = f.height, cam.depth = o.depth;
    struct Disturbed {   // (the redraws bind pipelines and push descriptors of their own)
        ~Disturbed() { descriptors_disturbed(); }
    } disturbed;
    // ((Triforce, 12-05) the scene's depth read-only for the redraws and the debug view below, home again after them
    // (depth_layouts.h); GENERAL with RX_VK_DEPTH_LAYOUTS=0)
    const DepthLayoutScope depth_read(cmd, o.depth, depth_read_layout());
    const RedrawTarget into{f.motion, o.last, o.jitter_before};
    const int actors = motion_mode() == kMotionCapture
                           ? capture_motion(cmd, cam, o.before, o.reproject, f.width, f.height, dview, o.history, captures, into)
                           : actor_motion(cmd, cam, o.before, o.reproject, f.width, f.height, dview, o.history, into);
    if (actors) full_barrier(cmd);
    // (RX_VK_DLSS_DEBUG: chain()'s view of it, from dlss_prep.comp's pass reading FSR's motion into FSR's colour: bit 2 the
    // motion as it is now, with bit 3 grey and blue where a draw has its own. Its depth image is not written then)
    static const char* const debug = getenv("RX_VK_DLSS_DEBUG");
    static const bool show_motion = debug && (!strcmp(debug, "motion") || !strcmp(debug, "actors"));
    static const bool show_own = debug && !strcmp(debug, "characters");
    if (show_motion || show_own) {
        struct {
            float reproject[16];
            float jitter[2];
            int32_t size[2];
            int32_t flags;
        } pc{};
        static_assert(sizeof pc == 84, "dlss_prep.comp's push constants");
        std::memcpy(pc.reproject, o.reproject, sizeof pc.reproject);
        pc.jitter[0] = o.jitter[0], pc.jitter[1] = o.jitter[1];
        pc.size[0] = (int32_t)f.width, pc.size[1] = (int32_t)f.height, pc.flags = show_own ? 4 | 8 : 4;
        const VkDescriptorImageInfo info[5] = {{s.point, dview, depth_read_layout()},
                                               {s.point, dview, depth_read_layout()},
                                               {VK_NULL_HANDLE, f.color, VK_IMAGE_LAYOUT_GENERAL},
                                               {VK_NULL_HANDLE, f.depth, VK_IMAGE_LAYOUT_GENERAL},
                                               {VK_NULL_HANDLE, f.motion, VK_IMAGE_LAYOUT_GENERAL}};
        VkWriteDescriptorSet w[5]{};
        for (uint32_t i = 0; i < 5; i++) {
            w[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w[i].dstBinding = i, w[i].descriptorCount = 1, w[i].pImageInfo = &info[i];
            w[i].descriptorType = i < 2 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        }
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.prep);
        vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.prep_layout, 0, 5, w);
        vkCmdPushConstants(cmd, s.prep_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        vkCmdDispatch(cmd, (f.width + 7) / 8, (f.height + 7) / 8, 1);
        full_barrier(cmd);
    }
    return actors;
}

/// ((Triforce) RX_VK_FG_BLENDED_MOTION_LOG=1) A line of the blended draws of this frame at most once a second: how many there are,
/// how many found their copy of the frame before (hits) and how many did not (misses), then each kind of draw with its count and
/// how many of those paired: program key, topology (Vulkan's), vertices, the copy of an instanced draw (inst i/n) and the blend of
/// colour target 0 (src_rgb/dst_rgb/eq_rgb, src_a/dst_a/eq_a: NVN's codes). paired[i] says whether list[i] was drawn into the motion.
/// Format: "vk: blended motion: N draws, H paired, M not, D wrote depth: [program P topo T verts V[ inst i/n] blend rgb S/D/E a S/D/E xN paired K] ..."
/// (depth_draws: how many of the blended draws wrote the generator's depth this frame)
void blended_log(State& s, const std::vector<State::Captured>& list, const std::vector<char>& paired, size_t hits, int misses,
                 int depth_draws, uint64_t cover_copies) {
    static const bool on = getenv("RX_VK_FG_BLENDED_MOTION_LOG") && atoi(getenv("RX_VK_FG_BLENDED_MOTION_LOG")) != 0;
    if (!on || list.empty()) return;
    const auto t = std::chrono::steady_clock::now();
    if (t - s.blended_log_at < std::chrono::seconds(1)) return;
    s.blended_log_at = t;
    std::string line = "vk: blended motion: " + std::to_string(list.size()) + " draws, " + std::to_string(hits) + " paired, " +
                       std::to_string(misses) + " not, " + std::to_string(depth_draws) + " wrote depth";
    // (the cover's threshold, the copies of the scene's colour made so far, and what the redraws found of them since the last line)
    line += " cover " + std::to_string(dlss_actor::kCoverThreshold) + " copies " + std::to_string((unsigned long long)cover_copies) + cover_found();
    line += ":";
    struct Sig {
        uint64_t program, blend;
        int topo, verts, n, paired, inst, inst_n;
    };
    std::vector<Sig> sigs;
    for (size_t i = 0; i < list.size(); ++i) {
        const auto& c = list[i];
        Sig* at = nullptr;
        for (auto& g : sigs)
            if (g.program == c.k.program && g.blend == c.k.blend && g.topo == (int)c.k.topology && g.verts == c.k.count &&
                g.inst == c.k.inst && g.inst_n == c.k.inst_n) at = &g;
        if (!at) {
            sigs.push_back({c.k.program, c.k.blend, (int)c.k.topology, c.k.count, 0, 0, c.k.inst, c.k.inst_n});
            at = &sigs.back();
        }
        ++at->n;
        if (i < paired.size() && paired[i]) ++at->paired;
    }
    for (const auto& g : sigs) {
        const uint64_t w = g.blend;   // (a byte each: src_rgb, dst_rgb, eq_rgb, src_a, dst_a, eq_a, as vk_draw.cpp packs them)
        char buf[240], inst[24] = "";
        if (g.inst_n > 0) std::snprintf(inst, sizeof inst, " inst %d/%d", g.inst + 1, g.inst_n);
        std::snprintf(buf, sizeof buf, " [program %016llx topo %d verts %d%s blend rgb %u/%u/%u a %u/%u/%u x%d paired %d]",
                      (unsigned long long)g.program, g.topo, g.verts, inst, (unsigned)(w & 0xff), (unsigned)(w >> 8 & 0xff),
                      (unsigned)(w >> 16 & 0xff), (unsigned)(w >> 24 & 0xff), (unsigned)(w >> 32 & 0xff), (unsigned)(w >> 40 & 0xff),
                      g.n, g.paired);
        line += buf;
    }
    logf("%s", line.c_str());
}

/// ((Triforce) RX_VK_FG_WORLD_HUD) The tagged UI pieces (speech bubbles: CaptureDraw::ui) drawn into the motion of
/// the frame generator's inputs (f.motion), after the scene's pieces: each one's own motion over the whole of its quad, with no
/// depth test (dlss_actor.frag: the ui word), from its positions this frame and the frame before's of the same key
/// (dlss_actor::key). A piece with no match the frame before writes nothing: it keeps the scene's motion behind it.
/// When: at the present, after the HUD stage of the frame (a bubble is recorded there, after the upscale's take_captures, so
/// any earlier point had the frame before's pieces against the one before that), right before the generator reads f.motion
/// (vk_framegen.cpp fsr3fi_frames). f is the inputs of this frame (its frame is f.frame: the present's counter may be one on, texture_frame()
/// having run); a piece whose stamp (Captured::frame) is not f.frame is left out, counted (ui_refuse), by world_ui_piece_drawn. Nothing is drawn without UI pieces: the command
/// stream is the one it was. RX_VK_FG_OWN_MOTION=0 (the camera's motion alone): none.
/// The blended draws also write the generator's depth, nearer than their own (25 % of the way).
/// What it does not touch: the depth (the bubble's pixels keep the scene's depth behind them in what the generator reads; a
/// bubble nearer than the scene could be taken for the scene at its edges by depth aware logic, as it was before this, with the
/// scene's motion behind it) and the chain's own motion, which an upscaler reads (it draws into the generator's inputs only,
/// and the upscalers have read theirs long before, at the upscale). With the chain's lock held. Returns the pieces drawn
int ui_motion(VkCommandBuffer cmd, const fsr3_inputs::Frame& f) {
    State& s = st();
    const uint64_t now = texture_frame_no();
    // (this frame's UI pieces and blended draws out of the list, each once; another frame's: refused)
    std::vector<State::Captured> pieces, blended;
    for (auto& c : s.captured) {
        if ((!c.k.ui && !c.k.blended) || c.used) continue;
        c.used = true;
        if (c.k.blended && !world_ui_piece_drawn(c.frame, f.frame, now)) blended_refuse(s);
        else if (!world_ui_piece_drawn(c.frame, f.frame, now)) ui_refuse(s);
        else if (c.k.blended) blended.push_back(c);
        else pieces.push_back(c);
    }
    if (pieces.empty() && blended.empty() && s.ui_before.empty() && s.blended_before.empty()) return 0;
    // (each kind in its own stream order and names: they never pair across kinds)
    stream_order::renumber(pieces, [](const State::Captured& k) { return k.k.stream_pos; },
                           [](State::Captured& k) -> uint64_t& { return k.key; });
    stream_order::renumber(blended, [](const State::Captured& k) { return k.k.stream_pos; },
                           [](State::Captured& k) -> uint64_t& { return k.key; });
    const fsr3_inputs::Frame::Own& o = f.own;
    static const bool camera_only = getenv("RX_VK_FG_OWN_MOTION") && atoi(getenv("RX_VK_FG_OWN_MOTION")) == 0;
    const bool usable = !camera_only && o.depth && f.motion && f.color && f.depth && f.width && f.height;
    const bool old_ok = o.history && s.ui_frame && s.ui_frame == o.last;
    // (what this frame's pieces are is the next frame's before, whatever follows: its key to the piece, of the frame ui_frame)
    struct Keep {
        State& s;
        const std::vector<State::Captured>& pieces;
        uint64_t now;
        const std::vector<State::Captured>* blended = nullptr;
        ~Keep() {
            s.ui_before.clear(), s.blended_before.clear();
            for (const auto& c : pieces) s.ui_before.emplace(c.key, c);
            if (blended) for (const auto& c : *blended) s.blended_before.emplace(c.key, c);
            s.ui_frame = now;
        }
    } keep{s, pieces, f.frame};
    keep.blended = &blended;
    if (!usable || !old_ok || (pieces.empty() && blended.empty())) return 0;
    if (!make_pipelines(false) || !make_capture_pipeline()) return 0;
    const VkImageView dview = depth_view(o.depth);
    if (!dview) return 0;
    Camera cam;
    std::memcpy(cam.current, o.current, sizeof cam.current);
    std::memcpy(cam.view, f.view, sizeof cam.view), std::memcpy(cam.proj, o.projection, sizeof cam.proj);
    cam.jitter[0] = o.jitter[0], cam.jitter[1] = o.jitter[1];
    camera_planes(cam);
    cam.width = f.width, cam.height = f.height, cam.depth = o.depth;
    struct Redraw {
        dlss_actor::CapturePush push;
        const State::Captured* c;
        BufferRef ib;
    };
    // (a draw and its copy of the frame before: what the redraw pushes, as the pieces and the blended draws both have it)
    const auto redraw_of = [&](const State::Captured& c, const State::Captured& b, Redraw* out) {
        BufferRef ib{};
        if (c.k.itype != dlss_actor::kNoIndices) {
            ib = gpu_buffer_bind(c.k.ibuf, (uint64_t)c.k.count << c.k.itype, false);
            if (!ib) return false;
        }
        dlss_actor::CapturePush push{c.address, b.address, c.first, b.first, c.count, b.count, {}, {}};
        for (int i = 0; i < 2; i++) {
            push.jitter_now[i] = c.own ? c.jitter[i] : cam.jitter[i];
            push.jitter_before[i] = b.own ? b.jitter[i] : f.own.jitter_before[i];
        }
        *out = {push, &c, ib};
        return true;
    };
    std::vector<Redraw> draws, blended_draws, blended_ui;   // (blended_ui: the blended draws that tested no depth)
    int blended_misses = 0;
    for (const auto& c : pieces) {
        const auto was = s.ui_before.find(c.key);
        if (was == s.ui_before.end()) continue;   // (no match: it writes nothing)
        Redraw r;
        if (redraw_of(c, was->second, &r)) draws.push_back(r);
    }
    // (the blended draws against their own kind's frame before: the hits and misses the log counts)
    std::vector<char> blended_paired(blended.size(), 0);
    for (size_t i = 0; i < blended.size(); ++i) {
        const auto& c = blended[i];
        const auto was = s.blended_before.find(c.key);
        if (was == s.blended_before.end()) { ++blended_misses; continue; }
        Redraw r;
        if (redraw_of(c, was->second, &r)) (c.k.no_depth ? blended_ui : blended_draws).push_back(r), blended_paired[i] = 1;
    }
    // (the blended draws also write the generator's depth, nearer than their own, when this frame's camera is a plain perspective
    // one with the game's reversed depth (the conversion needs its planes) and the pipeline with the second attachment could be
    // made; otherwise they write none)
    const float depth_percent = 25.0f;
    const bool depth_wanted = f.camera.flip_depth && cam.near_z > 0.0f && cam.far_z > cam.near_z &&
                              f.depth_image != VK_NULL_HANDLE && make_capture_depth_pipeline();
    // ((Triforce) the two blended batches keep to the pixels the selected draws painted, when this frame's picture before was copied and
    // its picture after taken (the same frame as the inputs'); otherwise they are drawn whole)
    CoverViews cover;
    uint64_t cover_copies = 0;
    {
        Cover& c = cover_state();
        std::lock_guard lk(c.mu);
        cover_copies = c.copies;
        if (!blended.empty()) {
            // (the pair of the frame these captures were recorded in: f.frame)
            c.last_inputs = f.frame;
            const CoverSlot* k = cover_find(c, f.frame);
            if (!k || !k->has_before) ++c.no_copy;
            else if (!k->has_after) ++c.no_after;
            else if (!k->before.view || !k->after.view) ++c.no_image;
            else ++c.bound, cover.before = k->before.view, cover.after = k->after.view, cover.threshold = dlss_actor::kCoverThreshold;
        }
    }
    blended_log(s, blended, blended_paired, blended_draws.size() + blended_ui.size(), blended_misses,
                depth_wanted ? (int)(blended_draws.size() + blended_ui.size()) : 0, cover_copies);
    if (draws.empty() && blended_draws.empty() && blended_ui.empty()) return 0;
    struct Disturbed {   // (the redraws bind pipelines and push descriptors of their own)
        ~Disturbed() { descriptors_disturbed(); }
    } disturbed;
    static const bool set_every = redraw_state::every(getenv("RX_VK_REDRAW_STATE"));
    // (a batch's draws, into the pass begun for it)
    const auto record = [&](const std::vector<Redraw>& list) {
        redraw_state::Pass set;
        set.all = set_every;
        for (const Redraw& d : list) {
            const CaptureDraw& k = d.c->k;
            vkCmdPushConstants(cmd, s.actor_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof d.push, &d.push);
            if (redraw_state::topology(set, (uint32_t)k.topology)) vkCmdSetPrimitiveTopology(cmd, k.topology);
            if (redraw_state::restart(set, k.restart)) vkCmdSetPrimitiveRestartEnable(cmd, k.restart ? VK_TRUE : VK_FALSE);
            if (k.itype != dlss_actor::kNoIndices) {
                const VkIndexType type = k.itype == 0 ? VK_INDEX_TYPE_UINT8_EXT : k.itype == 1 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
                if (redraw_state::index(set, (uint64_t)d.ib.buffer, (uint64_t)d.ib.offset, (uint32_t)type))
                    vkCmdBindIndexBuffer(cmd, d.ib.buffer, d.ib.offset, type);
                vkCmdDrawIndexed(cmd, (uint32_t)k.count, 1, 0, k.base_vertex, 0);
            } else {
                vkCmdDraw(cmd, (uint32_t)k.count, 1, (uint32_t)k.base_vertex, 0);
            }
        }
        vkCmdEndRendering(cmd);
        full_barrier(cmd);
    };
    // (one batch a kind, each with its depth mode: the pieces' first, as they were alone before)
    int drawn = 0;
    if (!draws.empty() && begin_redraw(cmd, s.capture, cam, o.before, o.jitter_before, o.reproject, f.width, f.height, dview, f.motion, dlss_actor::kModeUi))
        record(draws), drawn += (int)draws.size();
    // (the arrows: no depth test, so the UI rule, writing the generator's depth as the others do)
    if (!blended_ui.empty() &&
        begin_redraw(cmd, depth_wanted ? s.capture_depth : s.capture, cam, o.before, o.jitter_before, o.reproject, f.width, f.height, dview,
                     f.motion, dlss_actor::kModeUi, depth_wanted ? f.depth : VK_NULL_HANDLE, depth_percent, &cover))
        record(blended_ui), drawn += (int)blended_ui.size();
    if (!blended_draws.empty() &&
        begin_redraw(cmd, depth_wanted ? s.capture_depth : s.capture, cam, o.before, o.jitter_before, o.reproject, f.width, f.height, dview,
                     f.motion, dlss_actor::kModeFront, depth_wanted ? f.depth : VK_NULL_HANDLE, depth_percent, &cover))
        record(blended_draws), drawn += (int)blended_draws.size();
    return drawn;
}

/// ((Triforce) DLSS 5 (vk_dlss.cpp dlss_nr_chain) over AMD FSR 3.1's picture, as over an engine's: FSR's output (RGBA16F, ow x
/// oh) and its inputs' depth (1 - d where FSR flipped it: fsr3_math.h flip_depth) and motion at the render size. hdr: the
/// picture is linear HDR light (FSR 3.1 before the bloom). With the chain's lock held. The picture to show: DLSS 5's, or
/// FSR's own view where it does not run
VkImageView nr_over_fsr3(VkCommandBuffer cmd, const fsr3_inputs::Frame& in, VkImage output, VkImageView output_view, uint32_t ow,
                         uint32_t oh, bool hdr) {
    if (!dlss_nr_active() || !output || !output_view || !in.depth_image || !in.motion_image) return output_view;
    TemporalFrame f;
    f.output = {output, output_view, VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh};
    f.depth = {in.depth_image, in.depth, VK_FORMAT_R32_SFLOAT, in.width, in.height};
    f.motion = {in.motion_image, in.motion, VK_FORMAT_R16G16_SFLOAT, in.width, in.height};
    f.render_w = in.width, f.render_h = in.height;
    f.reset = in.reset;
    f.depth_reversed = in.camera.flip_depth;
    f.nr_scale = dlss_nr_scale();
    TemporalImage picture;
    struct Disturbed {   // (DLSS 5's passes push their own descriptors)
        ~Disturbed() { descriptors_disturbed(); }
    } disturbed;
    return dlss_nr_chain(cmd, f, hdr, picture) ? picture.view : output_view;
}

/// AMD FSR 3.1 before the bloom: its picture (vk_fsr3.cpp fsr3_pre) back into the scene's colour target at the scene's
/// size, and the same into the copy when it scaled up, as the chain's own pass does for its engines. captures: this frame's
/// draws that stored their positions, which temporal_pre_tonemap took ((Triforce, FSR3-03) drawn into FSR's motion by
/// fsr3_motion: they were taken here a second time before and thrown away, the motion the camera's alone)
bool pre_fsr3(VkCommandBuffer cmd, Texture* scene, VkImageView view, uint32_t rw, uint32_t rh, uint32_t ow, uint32_t oh,
              const std::vector<State::Captured>& captures) {
    State& s = st();
    const bool scaled = ow != rw || oh != rh;
    // ((Triforce) an RGBA16F scene too (RenoDX's HDR Native): FSR's picture back into it through the output pass's -DHDR
    // layout, and its copy in the scene's own format, as the chain does for its engines. It was left to the game's upscale)
    const bool wide = scene->format == VK_FORMAT_R16G16B16A16_SFLOAT;
    if (!make_pipelines(wide) || (scaled && !make_image(cmd, s.base, scene->format, rw, rh))) return false;
    struct Disturbed {
        ~Disturbed() { descriptors_disturbed(); }
    } disturbed;
    s.cam.valid = false;   // (each frame's own: FSR 3.1 keeps a camera of its own. The skinned draws: actor_motion's)
    s.asked = texture_frame_no(), s.holding = true;
    VkImageView picture = VK_NULL_HANDLE;
    const auto own_motion = [&](const fsr3_inputs::Frame& f) { return fsr3_motion(cmd, f, captures); };
    fsr3_inputs::Frame inputs;
    if (!fsr3_pre(cmd, scene, view, ow, oh, &picture, own_motion, &inputs) || !picture) return false;
    full_barrier(cmd);
    // ((Triforce) DLSS 5 over FSR's picture of the scene's linear light, as over an engine's before the bloom: its proxy)
    picture = nr_over_fsr3(cmd, inputs, fsr3::output_image(), picture, ow, oh, true);
    const int32_t opc[3] = {(int32_t)rw, (int32_t)rh, 1};
    VkDescriptorImageInfo info[2] = {{scaled ? s.linear : s.point, picture, VK_IMAGE_LAYOUT_GENERAL},
                                     {VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet w[2]{{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
    w[0].dstBinding = 0, w[0].descriptorCount = 1, w[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w[0].pImageInfo = &info[0];
    w[1].dstBinding = 1, w[1].descriptorCount = 1, w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    w[1].pImageInfo = &info[1];
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, wide ? s.out_hdr : s.out);
    vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.out_layout, 0, 2, w);
    vkCmdPushConstants(cmd, s.out_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof opc, opc);
    vkCmdDispatch(cmd, (rw + 7) / 8, (rh + 7) / 8, 1);
    if (scaled) {
        info[1].imageView = s.base.view;
        vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.out_layout, 0, 2, w);
        vkCmdDispatch(cmd, (rw + 7) / 8, (rh + 7) / 8, 1);
    }
    full_barrier(cmd);
    s.pre_pending = true, s.pre_frame = texture_frame_no(), s.pre_scene = scene, s.pre_drawn++;
    s.pre_scene_id = scene->id, s.pre_scene_noted = texture_destroyed_count();
    s.pre_final = nullptr, s.pre_direct = false, s.pre_miss_run = 0, s.pre_touched = false;
    s.pre_picture = {picture, ow, oh};
    return true;
}

/// ((Triforce, FG-4, and why AMD's frame generation never made a frame: the lab's fgprobe1 log, RX 7900 XT) The engine drew
/// this frame (chain): frame generation's inputs (vk_fsr3_inputs.h, which AMD's frame generation, FSR 3.1's frame
/// interpolation and NVIDIA DLSS frame generation take) made from the same scene, where nothing else made them, and the
/// chain's own motion, what moves by itself drawn in it, copied over their camera's. Before, they were made at the gameplay
/// network's dispatch alone (vk_draw.cpp fsr3_stand_in): a network that does not translate on the card (the Render
/// resolution's shares on RDNA 3: "program 72ba090c70fe2614 not translated") is drawn by the engine through upscale_stub,
/// which never made them, so the present had no depth and motion and AMD's library was never given a frame; the
/// renderer's own interpolation made every one. scene: the texture the engine read (the network's input, or before the
/// bloom the scene's colour target itself, linear). With the chain's lock held (fsr3_inputs' lock is taken inside it, never
/// the other way round)
void fg_inputs_from_chain(VkCommandBuffer cmd, Texture* scene, VkImageView view, bool linear, uint32_t rw, uint32_t rh) {
    if (!fsr3_inputs::wanted() || fsr3_wanted() || !scene || !view) return;   // (FSR 3.1 upscaling makes its own)
    State& s = st();
    if (!fsr3_inputs::made_this_frame()) {
        fsr3_inputs::Frame f;
        if (!fsr3_inputs::prepare(cmd, scene, view, f, linear)) return;   // (it says why)
        descriptors_disturbed();
    }
    // ((Triforce) the tagged UI pieces are not drawn here: their own frame's present draws them, after the HUD stage)
    if (s.motion.image) (void)fsr3_inputs::chain_motion(cmd, s.motion.image, rw, rh);
}
}  // namespace

VkImageView temporal_nr_over(VkCommandBuffer cmd, const fsr3_inputs::Frame& f, VkImage output, VkImageView output_view,
                             uint32_t ow, uint32_t oh) {
    if (!dlss_nr_active()) return output_view;   // (Off with nothing of it made: no lock)
    State& s = st();
    std::lock_guard lk(s.mu);
    free_dead(false);   // (what DLSS 5 let go: the chain's upscale does this each frame, FSR 3.1's dispatch here)
    // (held as while an engine draws: temporal_idle lets it go 120 frames after FSR 3.1 last drew with it)
    s.asked = texture_frame_no(), s.holding = true;
    return nr_over_fsr3(cmd, f, output, output_view, ow, oh, false);
}

int temporal_fsr3_motion(VkCommandBuffer cmd, const fsr3_inputs::Frame* f) {
    State& s = st();
    std::lock_guard lk(s.mu);
    struct SkinsDone {   // (the skinned draws, each frame's own: actor_motion takes them, or they go here)
        State& s;
        ~SkinsDone() { s.skins.clear(); }
    } skins_done{s};
    if (!f && s.captured.empty()) return 0;   // (nothing stored this frame: the ring of their buffers stays where it is)
    free_dead(false);
    // (this frame's draws that stored their positions, once: the next frame's go into the next buffer of the ring)
    cover_take(cmd);
    const std::vector<State::Captured> captures = take_captures();
    if (!f) return 0;
    // (the redraws' buffers are the chain's: kept while FSR 3.1 draws, let go 120 frames after, temporal_idle)
    s.asked = texture_frame_no(), s.holding = true;
    return fsr3_motion(cmd, *f, captures);
}

int temporal_fsr3_ui_motion(VkCommandBuffer cmd, const fsr3_inputs::Frame& f) {
    State& s = st();
    std::lock_guard lk(s.mu);
    return ui_motion(cmd, f);
}

bool temporal_upscale(VkCommandBuffer cmd, uint64_t key, bool known, Texture* in, VkImageView in_view, Texture* out,
                      VkImageView out_view, uint32_t out_level) {
    const int mode = temporal_mode();
    if (mode == ur::GAME) return false;
    State& s = st();
    std::lock_guard lk(s.mu);
    if (pre_dispatch(cmd, mode, in, in_view, out, out_view, out_level)) return true;
    if (!known) {   // (another network of the upscale's shape: only the scene into the picture, the rest untouched and unsaid)
        const Camera& c = s.cam;
        // (the gameplay networks' own formats: they sample the scene's B10G11R11 colour and write the B10G11R11 picture.
        // Other cooperative-matrix networks of the same shape (one RGBA8 into A2B10G10R10, RGB9E5 into B10G11R11) are not it)
        if (!in || !out || !temporal_scene_format(in->format) || out->format != in->format ||
            (out->width >> out_level) <= in->width)
            return false;
        note_output(out, out_level);
        // (one in the gameplay networks' formats whose input is not this frame's scene: counted for the status line)
        if (!c.valid || texture_frame_no() - c.frame > 1 || in->width != c.width || in->height != c.height)
            return s.status_passed++, false;
        static std::atomic<uint64_t> told{0};
        if (told.exchange(key) != key) logf("vk: upscaler: network %016llx is the gameplay upscale (%ux%u -> %ux%u)",
                                            (unsigned long long)key, in->width, in->height, out->width >> out_level,
                                            out->height >> out_level);
    }
    free_dead(false);
    if (known && out && temporal_scene_format(out->format)) note_output(out, out_level);
    const Camera cam = s.cam;
    s.cam.valid = false;   // (each frame's own camera)
    struct SkinsDone {     // (the skinned draws, each frame's own too: actor_motion takes them, or they go here)
        State& s;
        ~SkinsDone() { s.skins.clear(); }
    } skins_done{s};
    // (and the draws that stored their positions: the next frame's go into the next buffer of the ring)
    cover_take(cmd);
    const std::vector<State::Captured> captures = take_captures();

    Engine& engine = engine_of(mode);
    if (!engine.e || engine.failed) return fail("it failed earlier");
    if (waiting(engine)) return fail("it failed: tried again in a moment");   // ((Triforce, FSR4-1) fail_again)
    s.asked = texture_frame_no(), s.holding = true;   // (not after a failure: what it holds is let go, temporal_idle)
    if (!in || !in_view || !out || !out_view) return fail("no input or output view");
    if (!cam.valid || texture_frame_no() - cam.frame > 1) return fail("no scene camera this frame");
    if (!there_still(cam)) return fail("the scene's colour or depth is gone");
    const uint32_t rw = in->width, rh = in->height;
    const uint32_t ow = std::max(1u, out->width >> out_level), oh = std::max(1u, out->height >> out_level);
    if (rw != cam.width || rh != cam.height) return fail("the input is not the scene's size");
    if (cam.depth->width != rw || cam.depth->height != rh || !(cam.depth->usage & VK_IMAGE_USAGE_SAMPLED_BIT) ||
        cam.depth->samples != VK_SAMPLE_COUNT_1_BIT || !(cam.depth->aspect & VK_IMAGE_ASPECT_DEPTH_BIT))
        return fail("unexpected scene depth");
    if (!temporal_scene_format(out->format) || out->format != in->format || !dlss_checks::scene_size_fits(rw, rh, ow, oh))
        return fail("unexpected output");
    chain_key = key;   // ((Triforce) the chain's markers: the network's program)
    if (!chain(cmd, mode, engine, cam, captures, in_view, rw, rh, ow, oh, out_view, nullptr, in->format, out->format)) return false;
    // ((Triforce, FG-4) frame generation's inputs from this frame's scene, with the chain's motion)
    fg_inputs_from_chain(cmd, in, in_view, in->format == VK_FORMAT_R16G16B16A16_SFLOAT, rw, rh);
    return true;
}

namespace {
/// The engine's frame: its inputs made from in_view (the scene's colour as it is sampled) and the camera's depth and motion,
/// its evaluation, and its picture written: into out_view (the upscale's output, squared back to linear), or with pre (the
/// scene's colour target, before the game's bloom and tone mapping: in_view is linear HDR light) back into pre itself, of
/// which out_view is then a view. Called with the chain's lock held
bool chain(VkCommandBuffer cmd, int mode, Engine& engine, const Camera& cam, const std::vector<State::Captured>& captures,
           VkImageView in_view, uint32_t rw, uint32_t rh, uint32_t ow, uint32_t oh, VkImageView out_view, const Texture* pre,
           VkFormat in_format, VkFormat out_format) {
    State& s = st();
    // (the engine is given linear HDR colour: before the bloom, or an RGBA16F scene's picture (local, RenoDX port: HDR
    // Native), which (Triforce, FSR4-3) AMD FSR 4 takes as DLSS does, in an HDR context (vk_fsr4.cpp make_context); else the
    // network's input, tonemapped, LDR. wide: the image the picture is written into is RGBA16F, the passes' -DHDR layout)
    const bool hdr = pre != nullptr || in_format == VK_FORMAT_R16G16B16A16_SFLOAT;
    const bool wide = out_format == VK_FORMAT_R16G16B16A16_SFLOAT;
    if (!engine.started) engine.started = true, engine.ok = engine.e->start();
    if (!engine.ok) {
        engine.failed = true;
        return fail("not available");
    }
    if (!make_pipelines(wide || (hdr && !pre))) {
        engine.failed = true;
        return fail("its shaders were not made");
    }
    const VkImageView dview = depth_view(cam.depth);
    if (!dview) return fail("no view of the scene depth");
    if (s.drawing != engine.e) {   // (another engine than the one before: that one's state let go, and a new history)
        if (s.drawing) {
            logf("vk: upscaler: %s in place of %s (frame %llu)", engine.e->name, s.drawing->name,
                 (unsigned long long)texture_frame_no());
            s.drawing->release();
        }
        s.drawing = engine.e;
        s.last_frame = 0;
    }
    // (DLAA, FSR's native AA: the engine at the render size, anti-aliasing alone; its picture then scaled to the output's by
    // dlss_out.comp. With them the 3D is drawn at full scale, temporal_full_scale. (Triforce, FSR4-2) The host reads that
    // scale once, at the start: one chosen in play while the 3D is drawn smaller scales it up to the output as the engine's
    // upscale does, until the next start draws it at full size, not anti-aliased at the smaller size and stretched)
    const bool native = temporal_rules::native_at(ur::full_scale(mode), rw, rh, ow, oh);
    const uint32_t dw = native ? rw : ow, dh = native ? rh : oh;
    // (from here commands are recorded, the engine's own too: whichever way this returns, the program's descriptor pushes are
    // gone from the bind point and are pushed again)
    struct Disturbed {
        ~Disturbed() { descriptors_disturbed(); }
    } disturbed;
    uint32_t iw = rw, ih = rh;
    const char* why = nullptr;
    const int ready = engine.e->prepare(cmd, rw, rh, dw, dh, hdr, &iw, &ih, &why);
    if (ready < 0) return fail_again(engine, why ? why : "it could not be made");   // ((Triforce, FSR4-1) not for good)
    if (ready == 0) return fail(why ? why : "not this frame");
    if (ready == 2) s.engines_made++, s.last_frame = 0;   // (made just now: a new history)
    if (!make_image(cmd, s.color, VK_FORMAT_R16G16B16A16_SFLOAT, iw, ih) ||
        !make_image(cmd, s.depth, VK_FORMAT_R32_SFLOAT, iw, ih) ||
        // ((Triforce, FG-4) the motion a copy's source too: frame generation's inputs take it, fg_inputs_from_chain)
        !make_image(cmd, s.motion, VK_FORMAT_R16G16_SFLOAT, iw, ih, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ||
        !make_image(cmd, s.output, VK_FORMAT_R16G16B16A16_SFLOAT, dw, dh) ||
        (pre && !native && !make_image(cmd, s.base, pre->format, rw, rh)))
        return fail("its images were not made");

    const uint64_t now = texture_frame_no();
    const uint64_t last = s.last_frame;
    // (Triforce, the hold of the last picture: vk_replay.cpp do_present) and after a present that held its frame: what was drawn
    // while new textures were still owed (the dummy in their place) is not carried into the picture shown after the hold
    // ((Triforce) and at a camera cut, as AMD's and NVIDIA's guides ask: framegen_rows.h kUpscalerCut, NX2navi's 2495391
    // thresholds, the time measured since the camera the engine was last given: the CPU's between two recordings, which
    // kUpscalerCut never takes under one 60th, so frames recorded back to back after a stall are no cut for it)
    const auto pose_time = std::chrono::steady_clock::now();
    const framegen_rows::Pose pose = framegen_rows::pose_of(cam.view);
    bool cut = false;
    if (last && now - last <= 2 && s.have_pose && !present_held_last()) {
        const float dt = (float)std::chrono::duration<double, std::milli>(pose_time - s.last_pose_time).count();
        cut = framegen_rows::camera_cut(s.last_pose, pose, dt, framegen_rows::kUpscalerCut);
        if (cut && s.cuts++ < 24) {
            float d2 = 0.0f;
            for (int i = 0; i < 3; i++) d2 += (pose.pos[i] - s.last_pose.pos[i]) * (pose.pos[i] - s.last_pose.pos[i]);
            logf("vk: %s: frame %llu: a camera cut (moved %.2f m in %.1f ms): a new history (%llu so far)", engine.e->name,
                 (unsigned long long)now, std::sqrt(d2), dt, (unsigned long long)s.cuts);
        }
    }
    s.last_pose = pose, s.last_pose_time = pose_time, s.have_pose = true;
    bool reset = !last || now - last > 2 || present_held_last() || cut;
    struct {
        float reproject[16];
        float jitter[2];
        int32_t size[2];
        int32_t flags;
    } pc{};
    // (RX_VK_DLSS_DEBUG=actors: the same view, the actor motion's pixels marked in it: actor_motion)
    static const bool show_motion = getenv("RX_VK_DLSS_DEBUG") && (!strcmp(getenv("RX_VK_DLSS_DEBUG"), "motion") ||
                                                                   !strcmp(getenv("RX_VK_DLSS_DEBUG"), "actors"));
    // (RX_VK_DLSS_DEBUG=characters: grey, and blue where a draw's own motion is not the camera's: redraw_tolerance)
    static const bool show_own = getenv("RX_VK_DLSS_DEBUG") && !strcmp(getenv("RX_VK_DLSS_DEBUG"), "characters");
    // (the motion without the jitter: from this frame's jittered clip space to the frame before's without its jitter.
    // A jitter moves clip x by jitter * w: taken off the previous matrix's first two rows)
    // (the frame before's camera as the engine last drew it: the buffer's own slot for it, 0x180, holds zeros in this version)
    float previous[16];
    std::memcpy(previous, s.last_vp, sizeof previous);
    dlss_math::unjitter(previous, s.last_jitter);
    const bool motion = !reset && dlss_math::reprojection(cam.current, previous, pc.reproject);
    if (!motion) reset = true;   // (without a valid reprojection, prior history has no mapping to this camera)
    pc.jitter[0] = cam.jitter[0], pc.jitter[1] = cam.jitter[1];
    pc.size[0] = (int32_t)rw, pc.size[1] = (int32_t)rh, pc.flags = (motion ? 1 : 0) | (show_motion ? 2 : 0) | (pre ? 16 : 0);

    const auto prep = [&] {
        const VkDescriptorImageInfo info[5] = {{s.point, in_view, VK_IMAGE_LAYOUT_GENERAL},
                                               {s.point, dview, depth_read_layout()},   // ((Triforce, 12-05) read-only: depth_read below)
                                               {VK_NULL_HANDLE, s.color.view, VK_IMAGE_LAYOUT_GENERAL},
                                               {VK_NULL_HANDLE, s.depth.view, VK_IMAGE_LAYOUT_GENERAL},
                                               {VK_NULL_HANDLE, s.motion.view, VK_IMAGE_LAYOUT_GENERAL}};
        VkWriteDescriptorSet w[5]{};
        for (uint32_t i = 0; i < 5; i++) {
            w[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w[i].dstBinding = i, w[i].descriptorCount = 1, w[i].pImageInfo = &info[i];
            w[i].descriptorType = i < 2 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        }
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, hdr && !pre ? s.prep_hdr : s.prep);
        vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.prep_layout, 0, 5, w);
        vkCmdPushConstants(cmd, s.prep_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        vkCmdDispatch(cmd, (rw + 7) / 8, (rh + 7) / 8, 1);
    };
    full_barrier(cmd);   // (the scene's colour and depth, written before)
    // ((Triforce, 12-05) the scene's depth read-only for the inputs pass and the redraws, home again before the engine's evaluation,
    // which reads its own copy of it (s.depth): depth_layouts.h; GENERAL with RX_VK_DEPTH_LAYOUTS=0)
    DepthLayoutScope depth_read(cmd, cam.depth, depth_read_layout());
    checkpoint_mark(cmd, chain_key, 'U');   // ((Triforce) RX_VK_CHECKPOINTS: the chain's own markers, chain_key)
    {   // ((Triforce, 12-03) the chain's parts by name in RX_VK_PASS_TIMING's report: they were its unnamed "glue")
        GprofSpan gp(cmd, "upscaler: inputs (colour, depth, camera motion)");
        prep();
    }
    chain_barrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT);   // (prep's images)
    // (what moves by itself: the draws drawn again over the camera's motion from the positions they stored, with their own;
    // or the skinned draws from their bones (RX_VK_DLSS_ACTORS=bones))
    const RedrawTarget into{s.motion.view, last, s.last_jitter};   // (the chain's own motion, its history the engine's)
    int actors = 0;
    {
        GprofSpan gp(cmd, "upscaler: own motion (draws drawn again)");
        actors = motion_mode() == kMotionCapture ? capture_motion(cmd, cam, previous, pc.reproject, rw, rh, dview, motion, captures, into)
                                                 : actor_motion(cmd, cam, previous, pc.reproject, rw, rh, dview, motion, into);
        gp.items = actors;
    }
    if (actors)   // (the redraws into the motion: its attachment, and the poses' copies before them)
        chain_barrier(cmd, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                               VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT);
    if ((show_motion && actors) || show_own) {   // (RX_VK_DLSS_DEBUG=motion: the motion as it is now, the actors' in it)
        pc.flags = show_own ? 4 | 8 : 4;
        prep();
        chain_barrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT);
    }
    depth_read.end();   // ((Triforce, 12-05) above)
    TemporalFrame f;
    f.color = s.color.shown(), f.depth = s.depth.shown(), f.motion = s.motion.shown(), f.output = s.output.shown();
    f.render_w = rw, f.render_h = rh;
    // (the jitter in render pixels, x right and y down)
    dlss_math::jitter_to_pixels(cam.jitter, rw, rh, f.jitter);
    f.reset = reset;
    if (cam.near_z > 0.0f) f.near_z = cam.near_z, f.far_z = cam.far_z, f.fov_y = cam.fov_y;
    if (!s.told_camera && cam.near_z > 0.0f) {
        s.told_camera = true;
        logf("vk: upscaler: the scene's camera: near %.3f, far %.1f, vertical field of view %.1f degrees", cam.near_z,
             cam.far_z, cam.fov_y * 57.29578f);
    }
    bool evaluated;
    checkpoint_mark(cmd, chain_key, 'E');
    {
        GprofSpan gp(cmd, "upscaler: the engine's evaluation");
        evaluated = engine.e->evaluate(cmd, f);
    }
    if (!evaluated)   // (the network writes its output over whatever the evaluation did)
        return fail_again(engine, "its evaluation failed");   // ((Triforce, FSR4-1) not for good)
    engine.retry.succeeded();   // ((Triforce, FSR4-1) a good one: the failures in a row counted from 0 again)
    full_barrier(cmd);
    upscale_lod_note(rw, rh, ow);   // ((Triforce, S8) the texture LOD bias for the next frames' scene: vk_draw.cpp)
    // ((Triforce, S1) the Sharpness row before the HUD: NVIDIA DLSS and DLAA have no sharpening of their own here, so their
    // picture goes through AMD FSR 3.1's RCAS pass at the row's value, as FSR 3.1's own does (FSR 4 sharpens in its own
    // dispatch; (Triforce) Intel XeSS has none of its own either, and goes through the same). Where it cannot run (vk_fsr3.h fsr3::rcas_ok) the picture stays as it is, and the window pass sharpens it.
    // ((Triforce) Nor over linear HDR light, before the bloom or RenoDX's RGBA16F scene: RCAS's limiter takes 1.0 for the
    // peak (sharpen_rules.h lone_rcas); there too the window pass sharpens, temporal_sharpens_3d saying so)
    checkpoint_mark(cmd, chain_key, 'O');
    // ((Triforce) DLSS 5 over the engine's picture, before the Sharpness row's RCAS and the HUD (vk_dlss.cpp dlss_nr_chain, its
    // own barriers; nothing while it is Off and nothing of it is made): its picture is the one taken from here on. hdr: the
    // engine's colour is linear HDR light (before the bloom, or an RGBA16F scene's), which the model sees through its proxy)
    f.nr_scale = dlss_nr_scale();
    TemporalImage engine_picture = f.output, nr_picture;
    if (dlss_nr_chain(cmd, f, hdr, nr_picture)) engine_picture = nr_picture;
    VkImageView picture = engine_picture.view;
    const bool scene_rgba16f = in_format == VK_FORMAT_R16G16B16A16_SFLOAT;
    chain_rgba16f.store(scene_rgba16f ? 1 : 0, std::memory_order_relaxed);
    const bool own_rcas = ur::is_dlss(mode) || ur::is_xess(mode);
    if (own_rcas && temporal_sharpness() > 0.0f && !sharpen_rules::lone_rcas(pre != nullptr, scene_rgba16f) &&
        !s.told_sharp_hdr)
        s.told_sharp_hdr = true, logf("vk: %s: its picture is linear HDR here (%s), which AMD's RCAS alone does not take: the "
                                      "Sharpness row sharpens at the window", engine.e->name,
                                      pre ? "before the bloom" : "RenoDX's RGBA16F scene");
    if (own_rcas && temporal_sharpness() > 0.0f && sharpen_rules::lone_rcas(pre != nullptr, scene_rgba16f) &&
        make_image(cmd, s.sharp, VK_FORMAT_R16G16B16A16_SFLOAT, s.output.width, s.output.height) &&
        fsr3::rcas(cmd, engine_picture.view, s.sharp.view, s.output.width, s.output.height, temporal_sharpness())) {
        picture = s.sharp.view;
        full_barrier(cmd);
        if (!s.told_sharp)
            s.told_sharp = true, logf("vk: %s: its picture sharpened by AMD's RCAS before the HUD (Sharpness %d%%)",
                                      engine.e->name, opts.sharpness);
    }
    {
        // (pre: the engine's picture back into the scene's colour target, at the scene's size: scaled down when the engine
        // scaled up, for the bloom and what else reads the scene. The picture itself is drawn from by the tone mapping,
        // temporal_pre_composite)
        if (pre) ow = rw, oh = rh;
        const int32_t opc[3] = {(int32_t)ow, (int32_t)oh, pre ? 1 : 0};
        const VkDescriptorImageInfo info[2] = {{native != (pre != nullptr) ? s.linear : s.point, picture, VK_IMAGE_LAYOUT_GENERAL},
                                               {VK_NULL_HANDLE, out_view, VK_IMAGE_LAYOUT_GENERAL}};
        VkWriteDescriptorSet w[2]{{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
        w[0].dstBinding = 0, w[0].descriptorCount = 1, w[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[0].pImageInfo = &info[0];
        w[1].dstBinding = 1, w[1].descriptorCount = 1, w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        w[1].pImageInfo = &info[1];
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, wide ? s.out_hdr : s.out);
        vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.out_layout, 0, 2, w);
        vkCmdPushConstants(cmd, s.out_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof opc, opc);
        vkCmdDispatch(cmd, (ow + 7) / 8, (oh + 7) / 8, 1);
        if (pre && !native) {   // (the same once more into the copy: what the scene holds now, texel for texel)
            const VkDescriptorImageInfo copy{VK_NULL_HANDLE, s.base.view, VK_IMAGE_LAYOUT_GENERAL};
            w[1].pImageInfo = &copy;
            vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.out_layout, 0, 2, w);
            vkCmdDispatch(cmd, (ow + 7) / 8, (oh + 7) / 8, 1);
        }
    }
    {   // (RX_VK_DLSS_BENCH=1: each mode's turn timed, from its 60th upscale to its last, and said when it ends)
        static const bool bench = env_switch("RX_VK_DLSS_BENCH") > 0;
        if (bench) {
            static std::chrono::steady_clock::time_point from;
            static uint64_t actor_draws_from = 0;
            const uint64_t n = bench_upscales.load(std::memory_order_relaxed), at = n % kBenchFrames;
            if (at == 60) from = std::chrono::steady_clock::now(), actor_draws_from = s.actor_draws;
            if (at == kBenchFrames - 1) {
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
                const double frames = (double)(kBenchFrames - 1 - 60);
                static const char* const names[3] = {"the camera's motion alone", "the bones", "the stored positions"};
                logf("vk: upscaler bench: %s: %.3f ms a frame (%.1f fps) over %d frames at %ux%u, %.0f draws drawn again a frame",
                     names[(n / kBenchFrames) % 3], ms / frames, 1000.0 * frames / ms, (int)frames, rw, rh,
                     (double)(s.actor_draws - actor_draws_from) / frames);
            }
            bench_upscales.fetch_add(1, std::memory_order_relaxed);
        }
    }
    s.last_frame = now;
    s.last_jitter[0] = cam.jitter[0], s.last_jitter[1] = cam.jitter[1];
    // (for the status line, temporal_status: the jitter the engine was given, in render pixels)
    s.status_jitter[0] = f.jitter[0], s.status_jitter[1] = f.jitter[1], s.status_motion = motion;
    s.status_drawn++;
    if (pre) {
        s.pre_pending = true, s.pre_frame = now, s.pre_scene = pre, s.pre_drawn++;
        s.pre_scene_id = pre->id, s.pre_scene_noted = texture_destroyed_count();
        s.pre_final = nullptr, s.pre_direct = false, s.pre_miss_run = 0, s.pre_touched = false;
        s.pre_picture = {picture, s.output.width, s.output.height};
        full_barrier(cmd);
    }

    std::memcpy(s.last_vp, cam.current, sizeof s.last_vp);
    // ((Triforce, FSR4-10) AMD FSR 4 by AMD's own rule, as FSR 3.1 (fsr3_math.h): 71 or 72 at Ultra Performance, where
    // NVIDIA's stops at 64)
    s.jitter.publish(rw, rh, ur::is_fsr4(mode) ? fsr3_math::jitter_phases(rw, dw) : (uint32_t)dlss_jitter_phases(rw, rh, dw, dh),
                     now);
    if (s.reason) logf("vk: %s draws the upscale again (frame %llu)", engine.e->name, (unsigned long long)now);
    s.reason = nullptr;
    // (RX_VK_DLSS_DEBUG=alternate, a test's reference: every other frame the game's own upscale over the engine's, which still
    // draws and keeps its history. A frame of it then has the game's picture of the frames either side to be measured against)
    static const bool alternate = getenv("RX_VK_DLSS_DEBUG") && !strcmp(getenv("RX_VK_DLSS_DEBUG"), "alternate");
    if (alternate && (now & 1) && !pre) return false;
    if (s.told_first != engine.e) {
        s.told_first = engine.e;
        // (the formats too: the scene's target can be RGBA16F while the network reads B10G11R11. hdr: the colour goes to the
        // engine as linear HDR)
        logf("vk: %s draws OoT's upscale: %ux%u -> %ux%u%s; the scene's target format %d, the network's input %d and output %d%s",
             name_of(mode), rw, rh, dw, dh, show_motion ? " (its motion shown)" : "", (int)cam.format, (int)in_format,
             (int)out_format, pre ? ": before the game's bloom and tone mapping, in the scene's colour target, HDR colour" : "");
    }
    return true;
}
}  // namespace

bool temporal_pre_point(const Texture* color0, uint64_t program, bool* late) {
    if (!color0 || !pre_wanted(temporal_mode())) return false;
    State& s = st();
    std::lock_guard lk(s.mu);
    if (s.pre_pending) (void)pre_scene_alive(s);
    // (pending from an earlier frame: that frame had no upscale's dispatch after it. Not this frame's)
    if (s.pre_pending && texture_frame_no() != s.pre_frame && color0 == s.pre_scene) s.pre_pending = false;
    if (s.pre_pending) {   // (the engine drew already: a draw into the scene now is one it did not see)
        if (color0 == s.pre_scene) {
            s.pre_touched = true;
            if (s.pre_late++ < 24)
                logf("vk: upscaler: program %016llx draws into the scene after the engine drew before the bloom (frame %llu)",
                     (unsigned long long)program, (unsigned long long)texture_frame_no());
            // (the first frames it happens in, 60 frames apart: the caller dumps the next frame, to see what they draw)
            const uint64_t now = texture_frame_no();
            if (late && s.pre_late_dumps < 3 && now - s.pre_late_frame > 60) *late = true, s.pre_late_frame = now, s.pre_late_dumps++;
        }
        return false;
    }
    if (!s.cam.valid || !s.cam.color || texture_frame_no() - s.cam.frame > 1) return false;
    // (a draw into the scene: the scene still being drawn. The point only as the first draw after the scene's last: a frame
    // whose first is another (the point learnt from a frame without the bloom, whose first was the tone mapping) is left to
    // the dispatch, which learns this frame's. Triforce: the rule is stream_order.h's, which the dry pass asks the same way)
    return stream_order::pre_point_step(s.pre_candidate, s.pre_key, color0 == s.cam.color, [&] {
        return State::PrePoint{program, color0->format, color0->width, color0->height};
    });
}

bool temporal_pre_point_dry(const Texture* color0, uint64_t (*program)(void*), void* ctx) {
    if (!color0 || !pre_wanted(temporal_mode())) return false;
    State& s = st();
    std::lock_guard lk(s.mu);
    // (pending: the caller records such a command buffer on the replay thread alone, before it gets here; and the rest as
    // temporal_pre_point, without its log of late draws, which only a pending frame has)
    if (s.pre_pending) return false;
    if (!s.cam.valid || !s.cam.color || texture_frame_no() - s.cam.frame > 1) return false;
    return stream_order::pre_point_step(s.pre_candidate, s.pre_key, color0 == s.cam.color, [&] {
        return State::PrePoint{program(ctx), color0->format, color0->width, color0->height};
    });
}

bool temporal_pre_pending() {
    if (!pre_wanted(temporal_mode())) return false;
    State& s = st();
    std::lock_guard lk(s.mu);
    return s.pre_pending;
}

Texture* temporal_pre_tonemap(VkCommandBuffer cmd) {
    const int mode = temporal_mode();
    if (!pre_wanted(mode)) return nullptr;
    State& s = st();
    std::lock_guard lk(s.mu);
    const Camera cam = s.cam;
    Texture* scene = const_cast<Texture*>(cam.color);
    // (AMD FSR 3.1: not one of the chain's engines, its own inputs and passes: pre_fsr3)
    const bool f3 = !chain_engine(mode);
    Engine* const engine = f3 ? nullptr : &engine_of(mode);
    // (anything unexpected: nothing here, and the upscale's dispatch draws as before, on the tone mapped picture)
    if (!cam.valid || !scene || (engine && (!engine->e || engine->failed || waiting(*engine))) || !there_still(cam))
        return nullptr;
    const uint32_t rw = cam.width, rh = cam.height;
    const VkImageUsageFlags need = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
    // (an RGBA16F scene too (local, RenoDX port): the engines' picture goes back into it through the pass's -DHDR layout,
    // AMD FSR 3.1's too (pre_fsr3))
    if (scene->width != rw || scene->height != rh || !temporal_scene_format(scene->format) ||
        (scene->usage & need) != need || scene->samples != VK_SAMPLE_COUNT_1_BIT || scene->layers != 1) {
        static bool told;
        if (!told)
            told = true, logf("vk: upscaler: the scene's colour target cannot be drawn into before the bloom (%ux%u, format %d, "
                              "usage %#x): the engine draws on the tone mapped picture", scene->width, scene->height,
                              (int)scene->format, (unsigned)scene->usage);
        return nullptr;
    }
    if (cam.depth->width != rw || cam.depth->height != rh || !(cam.depth->usage & VK_IMAGE_USAGE_SAMPLED_BIT) ||
        cam.depth->samples != VK_SAMPLE_COUNT_1_BIT || !(cam.depth->aspect & VK_IMAGE_ASPECT_DEPTH_BIT))
        return nullptr;
    // (an engine that scales up draws at the upscale's output size, as last seen. (Triforce, FSR4-2) So does a native AA
    // chosen in play while the 3D is still drawn smaller (it takes its full size at the next start): scaled up to the
    // output, not anti-aliased at the smaller size and stretched by the game's upscale after it (chain's native)
    uint32_t ow = rw, oh = rh;
    const uint32_t seen_w = s.out_w.load(std::memory_order_relaxed), seen_h = s.out_h.load(std::memory_order_relaxed);
    if (!ur::full_scale(mode) || (seen_w && seen_h && (seen_w > rw || seen_h > rh))) {
        ow = seen_w, oh = seen_h;
        if (!ow || !oh || !dlss_checks::scene_size_fits(rw, rh, ow, oh)) return nullptr;
    }
    const VkImageView view = depth_view(scene);   // (its colour, sampled by the inputs pass and written by the output pass)
    if (!view) return nullptr;
    free_dead(false);
    s.cam.valid = false;   // (each frame's own camera)
    struct SkinsDone {
        State& s;
        ~SkinsDone() { s.skins.clear(); }
    } skins_done{s};
    cover_take(cmd);
    const std::vector<State::Captured> captures = take_captures();
    s.asked = texture_frame_no(), s.holding = true;
    if (f3) return pre_fsr3(cmd, scene, view, rw, rh, ow, oh, captures) ? scene : nullptr;
    chain_key = 0;   // ((Triforce) the chain's markers: before the bloom, no network's program)
    if (!chain(cmd, mode, *engine, cam, captures, view, rw, rh, ow, oh, view, scene, scene->format, scene->format)) return nullptr;
    // ((Triforce, FG-4) frame generation's inputs from the scene before the bloom (linear), with the chain's motion: the
    // upscale's dispatch after it makes none (vk_fsr3.cpp fsr3_upscale, made_this_frame)
    fg_inputs_from_chain(cmd, scene, view, true, rw, rh);
    return scene;
}

bool temporal_pre_dispatch(VkCommandBuffer cmd, Texture* in, VkImageView in_view, Texture* out, VkImageView out_view,
                           uint32_t out_level, bool learn) {
    const int mode = temporal_mode();
    if (!pre_wanted(mode)) return false;
    State& s = st();
    std::lock_guard lk(s.mu);
    if ((learn || s.pre_pending) && out && temporal_scene_format(out->format) && in &&
        (out->width >> out_level) >= in->width)
        note_output(out, out_level);
    return pre_dispatch(cmd, mode, in, in_view, out, out_view, out_level, learn);
}

bool temporal_pre_composite(const Texture* color0, uint32_t width, uint32_t height, TemporalRetarget* k) {
    State& s = st();
    // ((Triforce, 12-04) nothing pending, nearly every draw: the locked test's answer without the lock. A write that comes
    // before this draw in the stream is seen (the same thread, or a segment's hand-off); one racing it is no earlier than
    // the lock taken first would have been)
    if (!s.pre_pending.load(std::memory_order_acquire)) return false;
    std::lock_guard lk(s.mu);
    if (!s.pre_pending || s.pre_final || !pre_scene_alive(s) || !color0 || color0 == s.pre_scene) return false;
    if (!temporal_scene_format(color0->format) || width != s.pre_scene->width || height != s.pre_scene->height)
        return false;
    s.pre_final = color0;
    // (the engine's picture is larger than the scene: the draw once more, into the upscale's output at its size)
    Texture* out = s.pre_out;
    const auto& pic = s.pre_picture;
    // (the output as the last frame's dispatch had it, unless that texture itself went since: with the video memory full
    // textures go in most frames, and by the generation each of those frames was left to pre_copy, the scene's size scaled up)
    if (!pic.view || (pic.width == width && pic.height == height) || !out || !there_still(s.pre_out_id, s.pre_out_noted))
        return false;
    if (out->width != pic.width || out->height != pic.height || !temporal_scene_format(out->format) ||
        !(out->usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) || out->samples != VK_SAMPLE_COUNT_1_BIT || out->layers != 1)
        return false;
    const VkImageView view = depth_view(out);
    if (!view) return false;
    k->target = out, k->target_view = view, k->width = out->width, k->height = out->height;
    k->from = s.pre_scene, k->to_view = pic.view;
    return true;
}

VkImageView temporal_pre_merged(VkCommandBuffer cmd) {
    State& s = st();
    std::lock_guard lk(s.mu);
    const uint32_t ow = s.pre_picture.width, oh = s.pre_picture.height;
    // (nothing drawn into the scene since, or no copy of it: the engine's picture as it is)
    if (!s.pre_pending || !s.pre_touched || !pre_scene_alive(s) || !s.base.image || s.base.width != s.pre_scene->width ||
        s.base.height != s.pre_scene->height)
        return s.pre_picture.view;
    const VkDescriptorType S = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, I = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    const VkDescriptorType types[4] = {S, S, S, I};
    if (!s.merge && !make_pipeline(DLSS_MERGE_COMP_SPV, sizeof DLSS_MERGE_COMP_SPV, types, 4, 8, s.merge_set, s.merge_layout, s.merge))
        return s.pre_picture.view;
    const VkImageView scene = depth_view(const_cast<Texture*>(s.pre_scene));
    if (!scene || !make_image(cmd, s.merged, VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh)) return s.pre_picture.view;
    const int32_t pc[2] = {(int32_t)ow, (int32_t)oh};
    const VkDescriptorImageInfo info[4] = {{s.linear, scene, VK_IMAGE_LAYOUT_GENERAL},
                                           {s.linear, s.base.view, VK_IMAGE_LAYOUT_GENERAL},
                                           {s.point, s.pre_picture.view, VK_IMAGE_LAYOUT_GENERAL},
                                           {VK_NULL_HANDLE, s.merged.view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet w[4]{};
    for (uint32_t i = 0; i < 4; i++) {
        w[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w[i].dstBinding = i, w[i].descriptorCount = 1, w[i].pImageInfo = &info[i];
        w[i].descriptorType = i < 3 ? S : I;
    }
    full_barrier(cmd);   // (the scene, drawn into just before)
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.merge);
    vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.merge_layout, 0, 4, w);
    vkCmdPushConstants(cmd, s.merge_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
    vkCmdDispatch(cmd, (ow + 7) / 8, (oh + 7) / 8, 1);
    full_barrier(cmd);
    descriptors_disturbed();
    static bool told;
    if (!told) told = true, logf("vk: upscaler: what the game draws into the scene after the engine's pass (the lens flare) is "
                                 "added to the engine's picture (frame %llu)", (unsigned long long)texture_frame_no());
    return s.merged.view;
}

void temporal_pre_composited(bool drawn) {
    State& s = st();
    std::lock_guard lk(s.mu);
    s.pre_direct = drawn;
    static bool told;
    if (drawn && !told)
        told = true, logf("vk: upscaler: the game's tone mapping draws at the output's size from the engine's picture (%ux%u), "
                          "into the upscale's output", s.pre_picture.width, s.pre_picture.height);
}


} // namespace mkwvk
