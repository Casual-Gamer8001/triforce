// Frame interpolation (vk_framegen.cpp): made frames shown between the game's (in a window; RX_VK_FRAMEGEN=0: off).
#pragma once

#include "vk_internal.h"

namespace mkwvk {

bool framegen_on();
/// ((Triforce) 12-02, Linux) The Frame generation row's choice for the frames: opts.framegen, or while the row is NVIDIA DLSS
/// (opts.dlssg; the choice zeroes opts.framegen) the card's multiplier, or after NGX failed the fallback's 2x
/// (dlss_checks.h effective_framegen). Every reader of the row's value reads this
int framegen_row_now();
/// NGX makes the frames now: the row is NVIDIA DLSS, NGX is available and has not failed (dlss_checks.h ngx_makes). Never on Windows
bool framegen_ngx_makes();
/// The row is NVIDIA DLSS and NGX failed this run: FSR 3.1 (where it can run) or the renderer's own make the frames at 2x
bool framegen_ngx_failed();
/// (Triforce) The frames the display thread shows for each of the game's now: 0 frame generation is off (the game's own
/// present), -1 Auto (a frame for each refresh of the screen, whatever the game's rate), else the row's multiplier, 2 to 8
/// (AMD FSR 3.1's 2x and AMD FSR 4's frame are 2). For vk_pace.cpp: what a limit on presented frames holds
int framegen_multiplier();
/// Records the frame's processing into the present's recording (src: the window texture's view, sw x sh, the crop
/// x, y, w, h); false when interpolation cannot run (the present goes to the window as without it)
bool framegen_record(VkCommandBuffer cmd, VkImageView src, uint32_t sw, uint32_t sh, const int crop[4]);
/// The first frame the last framegen_record made (null when it made none), w x h, GENERAL
VkImage framegen_made_image(uint32_t* w, uint32_t* h);
/// After that recording's submit (value): the display thread shows its frames
void framegen_queue(uint64_t value);
/// ((Triforce, 11-21, the performance audit's PRESENT-18) Each present, after framegen_queue: its images let go once it has
/// been off for 120 presents. recorded: this present recorded made frames (framegen_idle.h)
void framegen_idle(bool recorded);
/// (Triforce) The hold of the last picture (present_hold.h, vk_replay.cpp do_present). A frame held is not given to
/// framegen_record: the display thread shows the held picture (image GENERAL, w x h, crop as above or null; view: for the
/// window's passes, or null) once, after the frames it has still to show, and nothing is made from it
void framegen_queue_held(VkImage image, VkImageView view, uint32_t w, uint32_t h, const int crop[4]);
/// The first frame shown after a hold: no frame is made between it and the one before the hold (the in-house interpolation
/// shows it alone, AMD FSR 4 and FSR 3.1 start their history at it), as after a loading hitch
void framegen_new_history();
/// The last present held its frame: the frame drawn next starts the temporal upscalers' history anew (vk_temporal.cpp)
bool present_held_last();
/// The present under way shows the held picture: DLSS frame generation takes it as a frame with no scene (vk_dlssg.cpp)
bool present_hold_now();
/// The present under way is the first shown after a hold: DLSS frame generation starts anew at it
bool present_after_hold();
/// The window's present of an image (GENERAL, w x h; crop as above or null), vk_replay.cpp: the display thread's
void present_image(VkImage src, uint32_t w, uint32_t h, const int crop[4], VkImageView view = VK_NULL_HANDLE);
/// The Insert menu's upscaling of a frame to the window (dw x dh), recorded: the image to show, or null when it is off
VkImage framegen_scale(VkCommandBuffer cmd, VkImageView src, VkImage image, uint32_t sw, uint32_t sh, const int crop[4], uint32_t dw, uint32_t dh);
VkImageView framegen_scaled_view();   // (hookshot) the view of framegen_scale's last image
/// (Triforce) NVIDIA DLSS frame generation through Streamline's picture from before the HUD (vk_dlssg.h dlssg::hudless) for a
/// game frame's present, recorded into cmd after the picture's own copy into the swapchain image: from the picture (view, sw x
/// sh, crop), taken as the picture was (the window's scale; the HDR pass where hdr_pass) into rx, ry, rw x rh of an image of
/// full_w x full_h in full_format (the swapchain's), black beside it, VK_IMAGE_LAYOUT_GENERAL. False: none this present
bool framegen_hudless_for_dlssg(VkCommandBuffer cmd, VkImageView view, uint32_t sw, uint32_t sh, const int crop[4], uint32_t rx,
                                uint32_t ry, uint32_t rw, uint32_t rh, uint32_t full_w, uint32_t full_h, VkFormat full_format,
                                bool hdr_pass, VkImage* image, VkImageView* out_view);
/// (hookshot) The HDR10 picture of src's crop at dw x dh (the Insert menu's HDR), GENERAL; null: none (the SDR picture then)
VkImage framegen_hdr(VkCommandBuffer cmd, VkImageView src, uint32_t sw, uint32_t sh, const int crop[4], uint32_t dw, uint32_t dh);
/// (Triforce) Each present, outside any recording of framegen_record's: frame generation's unused resources are let go
void framegen_present_tick();
struct Texture;
/// ((Triforce, FG-2) The gameplay upscale's output (out, its level), just written by the upscale's dispatch or the upscaler in
/// its place, before the HUD is drawn into it: taken as frame generation's picture without the HUD for this frame (AMD's
/// library makes no frame without it). Nothing unless the Frame generation row is at AMD FSR and AMD's library can make the
/// frames; recorded into cmd, on whichever thread records the dispatch (vk_draw.cpp)
void framegen_hudless_note(VkCommandBuffer cmd, Texture* out, uint32_t level);
/// ((Triforce) 11-24) The gameplay upscale's picture (its output, at level), recorded right after the upscale wrote it, before
/// the game draws its HUD into it: copied while the Frame generation by row has AMD FSR 3.1 make the frames, so that
/// framegen_record can mark the HUD for it (what the game drew over the picture since) and interpolate the picture without it.
/// Anything else (null, another format or shape) is left alone. framegen_hudless_note calls it, and vk_draw.cpp's upscale_stub
void framegen_hud_before(VkCommandBuffer cmd, Texture* picture, uint32_t level);
/// ((Triforce) RX_VK_FG_WORLD_HUD) Frames are being made with a picture without the HUD (AMD FSR 3.1) and the option is not off
bool framegen_world_hud_on();
/// ((Triforce) RX_VK_FG_BLENDED_MOTION, on unless 0) Frames are being made with AMD FSR 3.1: the draws blended over the scene that test depth
/// and write none are given a motion of their own in its inputs (vk_draw.cpp push_capture, vk_temporal.cpp ui_motion)
bool framegen_blended_motion_on();
/// The view of that picture's copy (this present's, before the game's HUD) when picture is the one copied: a tagged world-space UI
/// draw into picture is drawn into the view as well. False: no second draw
bool framegen_world_target(const Texture* picture, VkImageView* view);
/// (counters, logged at the first and every 4096th: tagged draws seen by the replay; those drawn a second time)
void world_ui_note_tagged();
void world_ui_note_second();
/// ((Triforce) RX_VK_FG_HOLD_2D=1, off unless set) Frame generation holds on the game's 2D screens, its menus, movies and
/// loading screens (no 3D gameplay scene in this frame or the two before: framegen_scene_now): the game's frame alone,
/// whichever maker the row has (the renderer's own, AMD FSR 3.1, AMD FSR 4, NGX's DLSS), no made frame and no blend into
/// the first 3D frame after. Read once
bool framegen_hold_2d();
/// The gameplay upscale's dispatch (vk_draw.cpp: the network's own, a stand-in in its place, or upscale_stub's in place of one
/// that did not translate), its input and its output at out_level: this frame has a 3D gameplay scene. known: one of the
/// gameplay networks (into the scene's format); another network of the upscale's shape only when it scales up the size of
/// this frame's scene (vk_fsr3_inputs.h scene_seen), so a movie's or the pause screen's model view never counts. Nothing
/// unless framegen_hold_2d and frame generation are on. True: noted
bool framegen_note_scene_upscale(bool known, const Texture* in, const Texture* out, uint32_t out_level);
/// A 3D gameplay scene was noted (framegen_note_scene_upscale) in this frame or the two before
bool framegen_scene_now();
/// ((Triforce) 11-24) Who made the last set's frames (the FPS counter's Frame generation line, vk_menu.cpp perf_framegen_text)
enum { kMakerNone = 0, kMakerOwn = 1, kMakerFsr3 = 2, kMakerAmd = 3, kMakerNgx = 4 };
int framegen_maker();
/// (Triforce) The process is about to exit: nothing of frame generation calls into a vendor's library after this
void framegen_exiting();
/// Each present: ultrawide's menus (the Insert menu's setting to the game's side, the sides blurred or black while a menu shows)
void wide_sides_tick();
/// Whether ultrawide's menu sides can show at all: Ultrawide with a margin and the Insert menu's setting on
bool wide_sides_possible();

} // namespace mkwvk
