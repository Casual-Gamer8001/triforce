// (Triforce, 12-10) When the late pages' second copy on the GPU (RX_VK_LATE_GPU, vk_memory.cpp late_gpu_mode) is held back, and a
// capture waits on the CPU for its late pages' write-back as RX_VK_LATE_GPU=0 does (vk_memory.cpp late_gpu_held).
//
// The second copy lets a capture take a late page (one a submission still on the GPU writes back) without waiting, and puts that
// submission's results into the page on the GPU afterwards. It is right only while that copy lands before the game reads them.
// Extra GPU work in the frame pushes it past the game's read, and then the game's own GPU-measured loops read the frame before's
// values:
//   frame generation (12-05): the made frames' work. The game's frames flipped between two lightings 45-70 times in 18 s at
//                 Death Mountain Trail (FSR 3.1 at 2x); 0 with the CPU's wait.
//   ray tracing (12-10): the parts' passes (the rays, their histories, the scene's top level). OoT's hemisphere ambient (the
//                 light block's words 292..298, which the game sets from what the GPU measured) wound up: x1.2 to x1.8 a frame
//                 to the game's clamp of 1e4, the picture white, then down and up again. Graveyard 22:00 with every part on:
//                 the sky word over 1 in 31-39 % of the frames and over 100 in 5-23 %. With RX_VK_LATE_GPU=0: 0 of 3391 frames
//                 over 1. Any one part alone did it (ambient occlusion the most), and a long frame (a player's hitch, the
//                 lab's shot burst) set it off with no part's history involved.
// So the copy is held while either runs. Nothing changes for a player with neither: the copy goes on as before.
//   RX_VK_LATE_GPU_FG=1   the copy kept with frame generation (as before 12-05)
//   RX_VK_LATE_GPU_RT=1   the copy kept with a ray tracing part on (as before 12-10)
// tests/test_late_gpu_hold.py
#pragma once
#include <cstdlib>

namespace mkwvk::late_gpu_hold {

enum : unsigned { kFrameGeneration = 1, kRayTracing = 2 };

/// A switch's text: set and not 0 keeps the copy
inline bool keep(const char* text) { return text && *text && std::atoi(text) != 0; }

/// Why the copy is held now, a set of the bits above (0: it is not held). framegen: any frame generation makes frames this frame;
/// rt: a ray tracing part draws this frame (rt::on(): the rows as the frame latched them, 0 on a device without ray queries)
inline unsigned why(bool framegen, bool keep_framegen, bool rt, bool keep_rt) {
    return (framegen && !keep_framegen ? kFrameGeneration : 0u) | (rt && !keep_rt ? kRayTracing : 0u);
}

} // namespace mkwvk::late_gpu_hold
