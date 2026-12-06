// ((Triforce, 12-05) Depth and stencil targets in the layouts made for them, and a pass's depth clear made by the pass's load
// (docs/depth-layouts.md: every place in gpu/vk that makes, clears, copies, samples, reads back, resolves, blits, dumps or binds a
// depth or stencil image, and the layout it is in there). Apart from Vulkan's calls so that tests/test_target_layouts.py can run
// the rules.
//
// Every depth or stencil image used to stay in GENERAL, where the GPUs keep no depth compression (AMD's HTILE, NVIDIA's and Intel's
// own) and make no fast depth clear. With the rule an image with a depth or stencil aspect is in DEPTH_STENCIL_ATTACHMENT_OPTIMAL
// ("home") at both ends of every command buffer, between render passes and after every operation that touches it. Only inside a
// draw pass (vk_draw.cpp begin_pass to end_pass: its depth target read-only, or GENERAL where a draw samples the target it writes,
// and the depth textures its draws sample read-only), or for the length of one transfer, clear, readback, dump or sampling pass
// (vk_texture.h DepthLayoutScope), is it in another layout, and it goes back home when that ends. No layout is kept with a texture
// from one command buffer to the next: the replay's helper threads record a frame's segments at once, a recording's uploads go
// into a command buffer of their own that runs first (or into another segment's), the recorder thread ends and submits the parts,
// frame generation and the presents record on threads of their own, and each command buffer is right on its own whatever order
// they were recorded in. RX_VK_DEPTH_LAYOUTS=0: every one in GENERAL and every depth clear as before.
#pragma once

#include <cstdint>
#include <vulkan/vulkan_core.h>

namespace depth_layouts {

/// RX_VK_DEPTH_LAYOUTS: unset or anything but "0", on; "0", off (GENERAL everywhere, as before)
inline bool on_from(const char* env) { return !(env && env[0] == '0' && env[1] == 0); }
/// ((Triforce, 12-05) Unset: on for every GPU but NVIDIA's (vendor 0x10DE); set, as on_from says. The lab's RTX ran about 2%
/// slower with them on (the castle gate road, two interleaved pairs: 102.2 and 102.2 fps against 104.3 and 104.5) and its
/// Vulkan validation tour of 11 areas had no layout message either way; what they unlock is the depth compression and the
/// fast depth clears AMD's (HTILE) and Intel's GPUs keep only in the optimal layouts)
inline bool on_for(const char* env, uint32_t vendor) { return env && *env ? on_from(env) : vendor != 0x10DEu; }

/// A depth or stencil image's layout between passes, at both ends of every command buffer and after every operation on it
inline VkImageLayout home(bool on) {
    return on ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL;
}
/// The layout a depth texture is sampled in (a draw's, a dispatch's, the upscalers' inputs, the ambient occlusion, ReShade)
inline VkImageLayout read(bool on) {
    return on ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL;
}

/// A draw's depth target in its pass. samples: the draw samples that texture (any of its views); writes: it writes depth or stencil;
/// open_read_only: the pass open on these targets has it read-only. GENERAL where the draw samples the target it writes (a feedback
/// loop: only GENERAL is both an attachment that is written and a sampled image), read-only where it samples it and writes neither,
/// or writes nothing into a pass already read-only (no new pass for it); else home
inline VkImageLayout attachment(bool on, bool samples, bool writes, bool open_read_only) {
    if (!on) return VK_IMAGE_LAYOUT_GENERAL;
    if (samples && writes) return VK_IMAGE_LAYOUT_GENERAL;
    if (samples || (!writes && open_read_only)) return VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    return VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
}
/// A depth texture a draw samples: its descriptor's layout, and the one it is in while the draw's pass is open. The draw's own
/// depth target in a feedback loop is GENERAL, as its attachment is (attachment above); any other is read-only
inline VkImageLayout sampled(bool on, bool feedback_target) {
    if (!on || feedback_target) return VK_IMAGE_LAYOUT_GENERAL;
    return VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
}
/// The depth attachment's store: none for a read-only one (nothing written; a store would count as a write of an image the pass
/// samples), else stored
inline VkAttachmentStoreOp store(VkImageLayout layout) {
    return layout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL ? VK_ATTACHMENT_STORE_OP_NONE : VK_ATTACHMENT_STORE_OP_STORE;
}

/// One layout change of a whole image. It waits for everything before it and everything after it waits for it, as full_barrier
/// orders work (each is made next to a pass's start or end, or a transfer's own full barriers, where no stage is worth singling
/// out). discard: the contents need not be kept (oldLayout UNDEFINED), only for an operation that writes every level, layer and
/// aspect next; the writes before are still waited for, so none lands after it
struct Barrier {
    VkImageLayout old_layout, new_layout;
    VkPipelineStageFlags2 src_stage, dst_stage;
    VkAccessFlags2 src_access, dst_access;
};
inline Barrier barrier(VkImageLayout from, VkImageLayout to, bool discard) {
    return {discard ? VK_IMAGE_LAYOUT_UNDEFINED : from, to, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
            VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT};
}
/// Whether a change is recorded at all: never with the rule off, nor to the layout the image is in (unless its contents are dropped)
inline bool needed(bool on, VkImageLayout from, VkImageLayout to, bool discard) { return on && (from != to || discard); }

/// A transfer's clear (vkCmdClearDepthStencilImage) that writes every level, layer and aspect of the image: its old contents may be
/// dropped (barrier's discard)
inline bool whole_image(uint32_t base_level, uint32_t level_count, uint32_t levels, uint32_t base_layer, uint32_t layer_count,
                        uint32_t layers, uint32_t cleared_aspects, uint32_t image_aspects) {
    return base_level == 0 && level_count >= levels && base_layer == 0 && layer_count >= layers &&
           (cleared_aspects & image_aspects) == image_aspects;
}

/// A clear of a pass's depth target (vk_draw.cpp clear_depth_stencil) made by the pass's load (LOAD_OP_CLEAR, which the GPUs make
/// as a fast clear) instead of vkCmdClearAttachments in it: the rule on, the clear's rect the pass's whole area, and no pass already
/// open on these targets with its depth target home (that one goes on, and is cleared in it as before). A pass open another way
/// (read-only, GENERAL) is ended for the clear anyway
inline bool clear_by_load(bool on, bool open_home_on_targets, int32_t x, int32_t y, uint32_t w, uint32_t h, uint32_t area_w,
                          uint32_t area_h) {
    return on && !open_home_on_targets && x == 0 && y == 0 && w == area_w && h == area_h && w && h;
}

/// The pushed descriptors' word for an image info's view (vk_draw.cpp words_append and its kin): the view, with the layout folded
/// into its top byte when it is not GENERAL, so that a view pushed again in another layout is a change. With the rule off every
/// layout is GENERAL and the word is the view, as before
inline uint64_t view_word(uint64_t view, VkImageLayout layout) {
    return layout == VK_IMAGE_LAYOUT_GENERAL ? view : view ^ ((uint64_t)(uint32_t)layout << 56);
}

}   // namespace depth_layouts
