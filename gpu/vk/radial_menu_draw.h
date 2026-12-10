// (Triforce, the radial menus) The radial menus' overlay (radial_menu_draw.cpp): a radial menu while one is open, and the
// Assignable D-Pad's items around the game's HUD D-pad and on the pause menu's Equipment, Items and Collection pages. Drawn by
// vk_menu.cpp's overlays, on the render thread, with the menu and the start-up screen not shown.
#pragma once

#include "vk_ui.h"

namespace mkwvk {
/// Whether the overlay shows this present (and what it shows, kept for radial_overlay_draw): once a present, before it
bool radial_overlay_shown();
/// It drawn, after ui::begin, into c (the window's)
void radial_overlay_draw(ui::Ctx& c);
}   // namespace mkwvk
