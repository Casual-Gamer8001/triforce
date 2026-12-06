// (Triforce) A texture the GPU drew, evicted with a write-back: what each later pass does with it while its copies are on the
// GPU (vk_texture.cpp's retiring list, RX_VK_EVICT_WRITEBACK_WAIT=0). tests/test_evict_retire.py
//
// The write-back before an eviction submits its copies and waits for them in the present job (flush_textures,
// readback_submit_wait): the queue drains behind it, and the game's main thread waits the whole time on the present's fence
// (measured elsewhere on an RX 580 at 6.6 of 7.4 GB of VRAM: one such frame 320 ms, tex_frame_ms 318.7, main_blocked_ms
// 317.8). With the switch at 0 its copies go into the present's uploads instead, as the bake write-back's do
// (bake_writeback_step), and the texture stays in the cache, retiring, until a later pass finds the GPU past them: then its
// texels go into its memory and it goes. It changes when the texels reach the game's memory (two presents or more later)
// and when the VRAM is given back, so it is off unless asked for: RX_VK_EVICT_WRITEBACK_WAIT=0.
#pragma once
#include <cstdint>
#include <cstdlib>

namespace evict_retire {

enum class Step {
    Wait,     // the GPU is not past the copies yet
    Gone,     // destroyed another way meanwhile: only the staging buffer to free
    Remapped, // its guest pages unmapped or remapped since (texture_flush_to_guest): live again, its copy dropped (its texels
              // would land in the new mapping); texture_flush_to_guest wrote it into the old one
    Cancel,   // used, drawn into or finalized since it was chosen: live again, not written back (its image still has the texels)
    Stale,    // another image drawn into its storage since (evict_reason.h's write_back_stale): it goes, not written back
    Write,    // its texels into its memory, then it goes
};

struct Then { uint64_t last_frame, last_written; bool released; };   // (the texture as it was when chosen)

// (remapped: texture_flush_to_guest touched its storage since it was chosen; alive: still in the cache under the id it had;
// other_written: the newest drawing of another image over its storage, 0 for none)
inline Step step(uint64_t value, uint64_t completed, bool remapped, bool alive, const Then& then, uint64_t last_frame,
                 uint64_t last_written, bool released, uint64_t other_written) {
    if (value > completed) return Step::Wait;   // (its staging buffer too: the copies still write it)
    if (remapped) return Step::Remapped;
    if (!alive) return Step::Gone;
    if (last_frame != then.last_frame || last_written != then.last_written || released != then.released) return Step::Cancel;
    if (other_written > last_written) return Step::Stale;
    return Step::Write;
}

// The bytes the budget counts as going already: a retiring texture's are still in total_bytes until it goes, and a pass that
// did not count them chose more textures again for the same excess (on an 8 GB card at its limit, a second batch of copies)
inline uint64_t pending(uint64_t retiring_bytes, uint64_t total_bytes) { return retiring_bytes < total_bytes ? retiring_bytes : total_bytes; }

// The staging memory the copies on the GPU hold at most, as one of the waited batches did; one texture at least, however big
inline constexpr uint64_t kStaging = 512ull << 20;
inline bool room(bool none_retiring, uint64_t staging_out, uint64_t bytes) { return none_retiring || staging_out + bytes <= kStaging; }

// RX_VK_EVICT_WRITEBACK_WAIT: unset, empty or anything but 0 waits, as before; 0 retires (the copies with the present's uploads)
inline bool waits(const char* env) { return !env || !*env || std::atoi(env) != 0; }

} // namespace evict_retire
