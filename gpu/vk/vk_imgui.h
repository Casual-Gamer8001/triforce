// (hookshot) Dear ImGui over the window's image (vk_imgui.cpp, third_party/imgui): the context, its Vulkan backend on the
// renderer's device, the fonts, and the textures. The Insert menu, the FPS counter and the start-up screen draw with it
// (vk_menu.cpp, vk_ui.h). Nothing here runs while nothing is shown: no ImGui frame, no render pass.
#pragma once

#include "vk_internal.h"

struct ImFont;
struct ImTextureData;
struct ImDrawList;

namespace mkwvk::ui {

struct Fonts {
    ImFont* body = nullptr;      // (the start-up screen's texts: Clarimo UD Regular of the game's files, else Libertinus)
    ImFont* strong = nullptr;    // (Clarimo UD DemiBold)
    ImFont* heading = nullptr;   // (titles: Cetra Display Medium, the game's "Special" font)
    ImFont* menu = nullptr;      // (Triforce: the game's menus' text, its "Normal" font, Cetra Display Regular; null: body.
                                 // The menu draws with menu as its body and heading as its strong: vk_menu.cpp menu_ctx)
    ImFont* glyph = nullptr;     // (Triforce: the game's button icons, its "External" font, U+E040 on; null: none)
    ImFont* number = nullptr;    // (Triforce: the game's HUD digits, NinDev-Number; null: none)
};
/// (Triforce) A texture of the game's own menu skin, read from the player's game files (vk_game_tex.h), w x h texels; null
/// until they are read (a thread of its own, from the first begin on) or when the files have none
struct Art {
    ImTextureData* tex = nullptr;
    float w = 0, h = 0;
    bool mask = false;   // ((Triforce) one channel, white with its shape in alpha: the game's layout gives it its colour, as the drawing must)
};
const Art* art(const char* name);
/// (Triforce VR) The item panel's pictures (romfs/UI/Tex/Icon) and texts in a Mals language ("USen"): read on a thread from
/// the first call; item_icon null and item_text "" until then, or for a name the files do not have
void items_want(const char* mals);
const Art* item_icon(const char* actor);
const char* item_text(const char* label);
/// (Triforce VR) The format the overlays' pipeline draws into (the window images' views), UNDEFINED before the first begin
VkFormat draw_format();
/// (Triforce) The button icons' font asked for: read at the next begin, the one the game was served this run
/// (host/prompts.c: the controller's face) or the game's own
void want_glyphs();
/// (Triforce) The files of a folder whose names end in `ending`, by name; their names in UTF-8. None when the folder is
/// not there (the Debug tab's Scan amiibo page: the game folder's amiibo folder)
std::vector<std::string> folder_files(const std::string& dir, const char* ending);
/// (Triforce) The game's own files of one folder of its romfs whose names end in `ending`, each unpacked and handed to
/// `each` with its name, by name; in memory only, written nowhere. For the Debug tab's name pages (vk_menu.cpp), on a
/// thread of the caller's: it has its own reader. false: there is no romfs folder, or it is not the game's
bool game_files(const char* folder, const char* ending,
                const std::function<void(const std::string& name, const std::vector<unsigned char>& bytes)>& each);

/// A new ImGui frame for a w x h window image (the context made and the fonts loaded on the first call); false when ImGui
/// cannot draw here (no views of the window's images: the surface does not allow drawing into them)
bool begin(uint32_t w, uint32_t h);
const Fonts& fonts();
/// The start-up screen's logo (assets/hookshot.png), or null; its width over its height in *aspect
ImTextureData* logo(float* aspect);
/// ((Triforce, 12-05) Where the crest's own box (the plain crest's 512 x 468: its stones' layout) lies in the logo, x0 y0 x1 y1 as
/// shares of the logo: 0 0 1 1 but for a seasonal crest, whose Santa hat rises over the crest (nx2/logo_rgba.py, from the PNG's
/// text chunks); *season: the logo's season, "christmas" or ""
void logo_box(float box[4], const char** season = nullptr);
/// The frame's drawing over the window's image `index` (TRANSFER_DST_OPTIMAL before and after): new glyphs and textures
/// copied in on cmd first (no wait on the queue), then one render pass
void record(VkCommandBuffer cmd, uint32_t index, uint32_t w, uint32_t h);
/// The same over another image (TRANSFER_DST_OPTIMAL before and after, colour-attachment use, a view of it; headless, the
/// shots' RGBA: vk_replay.cpp RX_VK_SHOT_MENU)
void record_to(VkCommandBuffer cmd, VkImage image, VkImageView view, uint32_t w, uint32_t h);
/// ((Triforce, 11-22, N64 Classic) The frame's drawing in two, for the options under N64 Classic's TV (vk_menu.cpp
/// menu_tv_layer): the background list's (the options') into a layer of w x h, the window's place (x, y) at its corner,
/// cleared first and GENERAL after, for the TV's pass to sample; its colours premultiplied by their cover, encoded as the
/// picture is. Returns that layer's view, or null: nothing of the options, or no layer (record_rest then draws them over the
/// window as before). New glyphs and textures are copied in on cmd here, for the whole frame
VkImageView record_layer(VkCommandBuffer cmd, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
/// ...and the rest of that frame over the window's image `index` (as record): the foreground list (the FPS counter, the notice,
/// benchmark mode's panel), and what of the options lies beside the layer's place (black bars of another shape). Nothing
/// when record_layer did not draw this frame
void record_rest(VkCommandBuffer cmd, uint32_t index, uint32_t w, uint32_t h);
/// A present with nothing drawn: what record let go is destroyed once the GPU is done with it, all the same
void idle();
/// ((Triforce) the radial menus and the D-pad's items: a list of their own (vk_menu.cpp draw_overlays sets it each frame, null
/// when it has nothing), drawn over the window after ImGui's lists by record, record_rest, and onto VR's HUD panel by record_onto
extern ImDrawList* extra_list;
/// ((Triforce VR) when it was last set (steady clock, ns): draw_overlays runs only while something draws, so a list not set
/// again for a few frames is a menu closed since (extra_drawn), not one still open
extern uint64_t extra_set_at;
/// ...that list over an image (TRANSFER_DST_OPTIMAL before and after, a colour attachment, a view of it in draw_format) of
/// w x h, the window's rect (x, y, sw, sh) stretched over it: VR's HUD panel (gpu/vk/vk_xr.cpp overlay_onto_hud)
void record_onto(VkCommandBuffer cmd, VkImage image, VkImageView view, uint32_t w, uint32_t h, float x, float y, float sw, float sh);
bool extra_drawn();
/// ((Triforce) An image of the renderer's own (view, in GENERAL) as a texture the overlays draw: one descriptor set a view, kept
uint64_t view_texture(VkImageView view);   // (an ImTextureID)
/// The glyphs (printable ASCII) of every font at these pixel sizes, baked a few sizes a frame from the next begin on: the
/// menu's sizes, before it is first opened (no hitch then). Replaces the sizes asked for before; these stay marked used on
/// every frame drawn, so ImGui does not let them go before the menu opens
void prebake(const float* px, int n);

} // namespace mkwvk::ui
