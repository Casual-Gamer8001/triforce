/* (Triforce) RX_VK_FG_WORLD_HUD: when gpu/vk/vk_draw.cpp draws a tagged world-space UI draw (a speech bubble's, host/hos_ui_tag.h) a
   second time, into the picture without the HUD. Plain C so tests/test_world_hud.py compiles it as it is. The option and frame
   generation are asked in vk_framegen.cpp's framegen_world_target, which this is followed by (the picture it gives is the target). */
#pragma once
#include <stdint.h>

/* tag: the draw is tagged (NvnState::ui_tag); nested: this is the second draw itself; told: a parallel-replay segment whose draws the
   dry pass told (the copy is another segment's); pre_retarget: the draw is being recorded for the temporal upscaler; mesh, indirect:
   task/mesh and indirect draws are never tagged bubbles (their arguments are the GPU's); has_target: one colour target */
static inline int world_second_wanted(int tag, int nested, int told, int pre_retarget, int mesh, int indirect, int has_target) {
    return tag && !nested && !told && !pre_retarget && !mesh && !indirect && has_target;
}

/* (Triforce) A tagged piece gets a slot of its own in the own-motion chain, so it has its own motion (vk_draw.cpp
   push_capture, vk_temporal.cpp ui_motion): over near scenery the motion behind a bubble differs from the bubble's by 40-90 px,
   a 20-45 px error in a made frame. tag: the draw is tagged; nested: this is the second draw above (it stays out: the first
   draw is the one that stored its positions); pre_retarget: recorded for the temporal upscaler; feature_on: RX_VK_FG_WORLD_HUD;
   motion_wanted: the chain wants motion for a frame generator (temporal_capture_wanted); mesh, indirect, instances: as above.
   An untagged blended draw is never asked here: its motion stays the camera's (own_motion) */
static inline int world_ui_capture_wanted(int tag, int nested, int pre_retarget, int feature_on, int motion_wanted, int mesh,
                                          int indirect, int instances) {
    return tag && !nested && !pre_retarget && feature_on && motion_wanted && !mesh && !indirect && instances <= 1;
}

/* (Triforce) A UI piece is drawn into the motion of a frame generator's inputs when it was recorded in the frame
   those inputs were made in. piece: the piece's stamp (texture_frame_no when it was recorded, vk_temporal.cpp
   temporal_capture_draw); inputs: the inputs' frame (fsr3_inputs::Frame::frame, texture_frame_no when the upscale made them);
   present: texture_frame_no at the present. Both stamps are the counter before the frame's texture_frame() increments it. The
   present's own counter is not the test: by default (frame generation recorded after the submit) texture_frame() has run by then,
   so it is inputs + 1, and with RX_VK_SHOT_MADE it is inputs. It only bounds the inputs' age, as fsr3_inputs::take does (at most
   one frame, never from the future). A piece of another frame (the frame before's, never drawn) is refused */
static inline int world_ui_piece_drawn(unsigned long long piece, unsigned long long inputs, unsigned long long present) {
    return piece == inputs && present >= inputs && present - inputs <= 1;
}
