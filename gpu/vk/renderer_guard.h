// (Triforce) Every function the renderer gives the host (MkwVkRenderer, vk_api.h) behind cxx_escape's Entry: a C++
// exception out of one is said, with the function's name, and stops the game (cxx_escape.h escaped), where it went on into the
// host's C and ended the game with exception 0x20474343. One more call a function, which cannot be inlined across the table anyway.
// tests/test_cxx_escape.py checks that this list is every member of MkwVkRenderer but version.
#pragma once
#include "cxx_escape.h"
#include "vk_api.h"

namespace mkwvk {

inline void guard_renderer(MkwVkRenderer& t) {
#define MKWVK_GUARD(m) cxx_escape::Entry<&MkwVkRenderer::m>::wrap(t, #m)
    MKWVK_GUARD(start);
    MKWVK_GUARD(resize);
    MKWVK_GUARD(describe);
    MKWVK_GUARD(stats);
    MKWVK_GUARD(nvn_submit);
    MKWVK_GUARD(nvn_fence);
    MKWVK_GUARD(nvn_pushed);
    MKWVK_GUARD(nvn_replayed);
    MKWVK_GUARD(nvn_wait);
    MKWVK_GUARD(wait_writebacks_reading);
    MKWVK_GUARD(nvn_finish);
    MKWVK_GUARD(nvn_present);
    MKWVK_GUARD(nvn_register_texture);
    MKWVK_GUARD(nvn_register_sampler);
    MKWVK_GUARD(nvn_set_texture_pool_size);
    MKWVK_GUARD(nvn_texture_released);
    MKWVK_GUARD(nvn_program_released);
    MKWVK_GUARD(nvn_read_texels);
    MKWVK_GUARD(nvn_write_texels);
    MKWVK_GUARD(nvn_invalidate);
    MKWVK_GUARD(nvn_pool_created);
    MKWVK_GUARD(guest_imported);
    MKWVK_GUARD(nvn_vmap_changing);
    MKWVK_GUARD(nvn_texture_created);
    MKWVK_GUARD(nvn_event_signal);
    MKWVK_GUARD(option);
    MKWVK_GUARD(nvn_submit_q);
    MKWVK_GUARD(nvn_fence_q);
    MKWVK_GUARD(option_set);
    MKWVK_GUARD(screen_point);
    MKWVK_GUARD(frame_info);   // ((Triforce) the control bridge's, host/control.c)
    MKWVK_GUARD(shot);
    MKWVK_GUARD(setting);
    MKWVK_GUARD(setting_set);
    MKWVK_GUARD(jitter_sample);   // ((Triforce, version 22) the camera jitter's sample, host/rx_backend.c
    MKWVK_GUARD(nvn_program_created);
    MKWVK_GUARD(xr);   // ((Triforce VR) its table: vk_xr.cpp
    MKWVK_GUARD(radial_menu);   // ((Triforce) its table: radial_menu.cpp
    MKWVK_GUARD(nvn_ahead_ok);   // ((Triforce, 12-03) one frame ahead allowed now: host/nvn_native.c
    MKWVK_GUARD(radial_menu);    // ((Triforce, version 27) the radial menus' table: host/radial_menu_game.c
#undef MKWVK_GUARD
}

/// ((Triforce) the radial menus' table (vk_api.h MkwVkRadialMenu, gpu/vk/radial_menu.cpp), which the host's pad read and its
/// hooks in the game call: each of its functions behind the same Entry, once (radial_menu_table)
inline void guard_radial_menu(MkwVkRadialMenu& t) {
#define MKWVK_GUARD_RADIAL(m) cxx_escape::Entry<&MkwVkRadialMenu::m>::wrap(t, "radial_menu." #m)
    MKWVK_GUARD_RADIAL(pad);
    MKWVK_GUARD_RADIAL(used);
    MKWVK_GUARD_RADIAL(equip);
    MKWVK_GUARD_RADIAL(open);
    MKWVK_GUARD_RADIAL(enabled);
    MKWVK_GUARD_RADIAL(dpad_equip);
    MKWVK_GUARD_RADIAL(menu_page);
    MKWVK_GUARD_RADIAL(dpad_put_item);
    MKWVK_GUARD_RADIAL(dpad_gear);
    MKWVK_GUARD_RADIAL(dpad_mode);
    MKWVK_GUARD_RADIAL(gear_member);
    MKWVK_GUARD_RADIAL(gear_equip);
    MKWVK_GUARD_RADIAL(navi_advice);
    MKWVK_GUARD_RADIAL(save_slot);
    MKWVK_GUARD_RADIAL(hud_moves);
    MKWVK_GUARD_RADIAL(game_state);
    MKWVK_GUARD_RADIAL(n64_over_pause);
    MKWVK_GUARD_RADIAL(save_dir);
#undef MKWVK_GUARD_RADIAL
}

}   // namespace mkwvk
