// (hookshot) How the overlays look (vk_menu.cpp draws the menu, the FPS counter and the start-up screen with these).
// (Triforce) The menu is drawn as the game's own Options screen is: with the game's own textures (the System screens'
// header, column and caption plate, the option rows' plates and cursor: vk_game_tex.h, read from the player's game files at
// run time), its own fonts (Cetra Display, its button icons, its HUD digits: vk_imgui.cpp) and its own layout's numbers
// (UI/Layout2Archive's SystemOption_00, PaOptionBtnL_00, PaOptionBtnLevel_00, SystemOverlay_00, PaGuideKey_00,
// PaCommonBtnThin_00, MenuOverlay_00: positions and sizes in the layout's units, 3840 x 2160 with the origin at the screen's
// centre and y up; a texture's texel is 1.5 units). Where the game's files have no such textures (another game, a romfs
// without them) the same shapes are drawn as plain plates in the same colours.
// Sizes: c.s is pixels per point of a 720-line window (3 layout units); every text sits on a dark plate, white on brown.
#pragma once

#define IMGUI_DEFINE_MATH_OPERATORS
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "imgui.h"
#include "vk_imgui.h"
#include "vk_menu_i18n.h"   // ((Triforce) every text below is looked up in the menu's language first: i18n::tr)

namespace mkwvk::ui {

constexpr ImU32 rgba(int r, int g, int b, int a = 255) { return IM_COL32(r, g, b, a); }
inline ImU32 alpha(ImU32 c, float k) {
    const int a = (int)((c >> IM_COL32_A_SHIFT & 0xFF) * k);
    return (c & ~IM_COL32_A_MASK) | ((ImU32)std::clamp(a, 0, 255) << IM_COL32_A_SHIFT);
}

// ---- the palette ----
// (Triforce: the game's menus, measured on its own Options screen: kInk its texts' white, kValue the near-black panel a
// row's value sits on, kValueOn the orange plate of the value chosen (211,144,37) with its text in the same white, kDim the
// other half of a toggle (95,93,81: the white at a third over the panel). kType: the game's text sizes as Dear ImGui's: its 54
// units draw 65 high. The old overlay's golds stay for the start-up screen's bar. Where the game's layouts give a colour it is
// theirs (vk_game_tex.h: a material's white colour, linear, here in sRGB): kInk PaOptionBtnL_00's T_Option_00 and
// SystemOption_00's T_Caption_00 (1, 0.988, 0.776), kSeparator PaSlideListSeparator_00's three panes, kBgNoise SystemBG_00's
// P_Noise_00. kValue and kValueOn are the plain plates' colours where the game's textures are missing: with them the plates
// are vk_game_tex.h's value_plate and value_plate_on, the texture as the game colours it)
constexpr float kType = 1.2f;
// (Triforce) the menu's palette: the game's look (the Menu theme row and its Modern dark were taken out, 11-24)
struct Palette {
    ImU32 ink, ink_bright, soft, dim, gold, gold_hi, gold_ink, accent, edge, cell_dark, cell_name, cell_name_sel, bronze, column,
        banner_top, banner, banner_ink, banner_edge, tab_inset, box, box_edge, bar, listen, value, value_on, value_on_ink, cursor,
        cursor_glow, separator, bg_noise;
    float round;
};
constexpr Palette kGamePalette = {
    rgba(255, 254, 228), rgba(255, 254, 228), rgba(226, 218, 190), rgba(104, 100, 86), rgba(222, 152, 40), rgba(238, 168, 52),
    rgba(36, 24, 8), rgba(214, 170, 96), rgba(150, 122, 74, 200), rgba(44, 32, 17, 240), rgba(107, 80, 42, 255),
    rgba(124, 93, 49, 255), rgba(84, 64, 38), rgba(44, 36, 26, 244), rgba(150, 122, 78, 255), rgba(118, 94, 58, 255),
    rgba(255, 251, 238), rgba(40, 28, 14), rgba(60, 42, 22, 235), rgba(52, 38, 22, 250), rgba(122, 98, 64, 220),
    rgba(10, 8, 5, 200), rgba(150, 120, 40), rgba(24, 21, 14, 255), rgba(211, 144, 37, 255), rgba(255, 254, 228),
    rgba(255, 255, 255), rgba(163, 184, 255), rgba(75, 57, 34), rgba(28, 13, 13), 0};
// ((Triforce, 11-26) the cursors' glows as the game's (the lab's SDR shots, fitted: ui083_cursor_fit): the Options rows'
// 163,184,255 at 0.80 (it was 150,185,255 at 0.5 to 0.85, breathing over 2 s), the System list's buttons' bluer, at 0.72.
// The game's breathes little, over its CursorLoop's 40 frames (vk_menu.cpp ui_ctx's pulse): 0.76 to 0.84, 0.68 to 0.76
constexpr ImU32 kCmnCursorGlow = rgba(125, 161, 255);
constexpr float kCursorGlowBase = 0.76f, kCmnCursorGlowBase = 0.68f, kCursorGlowBreath = 0.08f;
// ((Triforce, 11-26) The glows with HDR on (glow_layers). The game blends its cursor's glow into its picture as sRGB codes
// and RenoDX then codes the picture for HDR10: the lab's HDR shot of the game's System list is its SDR shot coded so, pixel
// for pixel. Our overlay blends on HDR10's PQ codes (vk_imgui.cpp hdr10), where the same glow came out narrow and grey: the
// owner's "whiter compared to the vanilla's bluer white outline" (at 5 pixels out the game's 25,54,133 over its background,
// ours 43,61,90). A faint glow moves a PQ code about a third as far as it moves an sRGB code, and no one strength makes up
// for that both near the line and far out. So with HDR on each glow is drawn twice, each layer its own colour and strength,
// fitted to the game's glow as RenoDX codes it over the menus' browns (labbuild ui083_hdr_glow_layers.py): within 5 of 1023
// codes of it at 200 nits in Display P3, 5 to 7 at 100 to 400 nits and in BT.709; drawn once as in SDR, 22 to 34 off
struct GlowLayer {
    ImU32 col;
    float a;   // (its strength at the breath's middle)
};
constexpr GlowLayer kCursorGlowHdr[2] = {{rgba(144, 174, 255), 0.698f}, {rgba(143, 159, 255), 0.690f}};
constexpr GlowLayer kCmnCursorGlowHdr[2] = {{rgba(85, 116, 255), 0.627f}, {rgba(110, 159, 254), 0.622f}};
inline ImU32 kInk = kGamePalette.ink, kInkBright = kGamePalette.ink_bright, kSoft = kGamePalette.soft, kDim = kGamePalette.dim,
             kGold = kGamePalette.gold, kGoldHi = kGamePalette.gold_hi, kGoldInk = kGamePalette.gold_ink, kAccent = kGamePalette.accent,
             kEdge = kGamePalette.edge, kCellDark = kGamePalette.cell_dark, kCellName = kGamePalette.cell_name,
             kCellNameSel = kGamePalette.cell_name_sel, kBronze = kGamePalette.bronze, kColumn = kGamePalette.column,
             kBannerTop = kGamePalette.banner_top, kBanner = kGamePalette.banner, kBannerInk = kGamePalette.banner_ink,
             kBannerEdge = kGamePalette.banner_edge, kTabInset = kGamePalette.tab_inset, kBox = kGamePalette.box,
             kBoxEdge = kGamePalette.box_edge, kBar = kGamePalette.bar, kListen = kGamePalette.listen, kValue = kGamePalette.value,
             kValueOn = kGamePalette.value_on, kValueOnInk = kGamePalette.value_on_ink, kCursor = kGamePalette.cursor,
             kCursorGlow = kGamePalette.cursor_glow, kSeparator = kGamePalette.separator, kBgNoise = kGamePalette.bg_noise;
inline float kRound = 0;   // (plain plates' and boxes' corners, points: square in the game's look)
constexpr int kDimAlpha = 178;   // (the game behind the menu: the System screens darken it so)
// (Triforce) SystemBG_00's shade (P_Bg_00: black, SystemBgSh_00's alpha, a rounded dark middle that leaves the scene at the
// screen's edges) over its noise (P_Noise_00: kBgNoise, DecoNoise_00's alpha, 8 x 8 times across the screen as its texture's
// scale is). Their strengths are the layout's three values of 1, 0.4 and 0.7 for its pictures in their order (capture,
// noise, shade): 0.7 is the middle's darkness the screen was measured at (kDimAlpha, 178)
constexpr int kNoiseAlpha = 102, kShadeAlpha = 179;

/// The unit: pixels per point (a 720th of the window's height; 3 of the game's layout units). The game's menus have one
/// size, so the menu has too; *margin: kept for the callers that lay out from an edge (the game's guides sit 20 points in)
inline float unit(float h, int /*size*/, bool /*fullscreen*/, bool /*pad*/, float* margin) {
    *margin = h * (20.0f / 720.0f);
    return h / 720.0f;
}

struct Ctx {
    ImDrawList* d;
    Fonts f;
    float s;      // (pixels per point)
    float w, h;   // (the window, or the menu's 16:9 column of it)
    float safe;   // (the margin kept clear at each edge, pixels)
    bool pad;     // (a controller was the last input: its buttons in the prompts)
    int confirm_dot = 3, back_dot = 1;   // (the face buttons that confirm and go back: vk_menu_keys.h dot, 3 the bottom, 1 the right)
    // ((Triforce) the Controls page's Clear on a controller, kClear: the icon of the Switch button bound to its face button (the
    // game's icon font), or its name without one)
    const char* clear_icon = nullptr;
    const char* clear_name = "X";
    float pulse = 1;   // (the cursor's glow now, 0 to 1: the game's breathes)
    bool hdr10 = false;   // ((Triforce, 11-26) the overlay is blended on HDR10's PQ codes (vk_imgui.cpp hdr10): glow_layers' look
    bool over_game = false;   // (Triforce: drawn over the game's own Options screen: the guides' band hides the game's guides)
    // ((Triforce, 11-20) over_game: where the game's guides band ends at the right, in these pixels (game_grid.h
    // guide_band_x1): past w on a picture wider than the grid; w or less, the plate ends at w as before)
    float guides_x1 = 0;
    // ((Triforce) the keys the menu takes for the tabs and for Back, as the player bound the Switch's L, R and B (vk_menu.cpp
    // ui_ctx): the tab strip's ends and the guides name the same ones, as the game's own guides name its bindings)
    const char* key_tab_l = "Q";
    const char* key_tab_r = "E";
    const char* key_back = "Esc";
    // ((Triforce, 11-26) the options' Apply, kApply: the key bound to the Switch's X (Space unless rebound), and on a
    // controller the icon of the Switch button bound to its face button, or its name without one, as Clear's
    const char* key_apply = "Space";
    const char* apply_icon = nullptr;
    const char* apply_name = "Y";
};

/// A place of the game's layout (units from the screen's centre, y up) in pixels
inline ImVec2 at(const Ctx& c, float x, float y) { return ImVec2(c.w * 0.5f + x * c.s / 3, c.h * 0.5f - y * c.s / 3); }
inline float lu(const Ctx& c, float units) { return units * c.s / 3; }

inline ImVec2 size_of(ImFont* font, float px, const char* t, float wrap = 0) {
    return font->CalcTextSizeA(px, FLT_MAX, wrap, i18n::tr(t));
}
inline float text(Ctx& c, ImFont* font, float px, ImVec2 p, ImU32 col, const char* t, float wrap = 0) {
    t = i18n::tr(t);
    c.d->AddText(font, px, p, col, t, nullptr, wrap);
    return font->CalcTextSizeA(px, FLT_MAX, wrap, t).x;
}
/// Text wrapped at wrap pixels, its lines 1.3 em apart (ImGui's own wrap sets them 1 em apart: too tight for reading); its
/// height. draw false: measured only
inline float para(Ctx& c, ImFont* font, float px, ImVec2 p, ImU32 col, const char* t, float wrap, bool draw = true) {
    t = i18n::tr(t);
    const char* end = t + strlen(t);
    float y = 0;
    while (t < end) {   // ((Triforce) a line at a time: ImGui's wrap does not stop at a '\n', it drew it inside the line)
        const char* nl = static_cast<const char*>(memchr(t, '\n', (size_t)(end - t)));
        const char* line_end = nl ? nl : end;
        if (line_end == t) y += px * 1.3f;   // (an empty line)
        while (t < line_end) {
            const char* cut = font->CalcWordWrapPosition(px, t, line_end, wrap);
            if (cut == t) {   // (a word wider than the line: a letter at least, a whole UTF-8 one)
                cut = t + 1;
                while (cut < line_end && ((unsigned char)*cut & 0xC0) == 0x80) cut++;
            }
            if (draw) c.d->AddText(font, px, ImVec2(p.x, p.y + y), col, t, cut);
            y += px * 1.3f;
            t = cut;
            while (t < line_end && *t == ' ') t++;
        }
        t = nl ? nl + 1 : end;
    }
    return y > 0 ? y - px * 0.3f : 0;
}
/// The top to draw at for capitals centred on y: from the font's own ascent (fonts differ), a cap height of 0.7 em
inline float mid_top(ImFont* font, float px, float y) { return y - font->GetFontBaked(px)->Ascent + 0.35f * px; }
inline float text_mid(Ctx& c, ImFont* font, float px, float x, float y, ImU32 col, const char* t) {
    return text(c, font, px, ImVec2(x, mid_top(font, px, y)), col, t);
}
inline void text_mid_centre(Ctx& c, ImFont* font, float px, float cx, float y, ImU32 col, const char* t) {
    text_mid(c, font, px, cx - size_of(font, px, t).x * 0.5f, y, col, t);
}
inline void text_mid_right(Ctx& c, ImFont* font, float px, float x, float y, ImU32 col, const char* t) {
    text_mid(c, font, px, x - size_of(font, px, t).x, y, col, t);
}
/// A line cut to w: as it is, or its longest whole characters with "..." that fit (a utf-8 sequence is never
/// split). out is what to draw; the width drawn (0: nothing fits)
/// ((Triforce) t in the menu's language: out is the translated text, drawn as it is, not looked up again)
inline float fit_text(const char* t, ImFont* font, float px, float w, std::string* out) {
    out->clear();
    if (!t || !*t || w <= 0) return 0;
    t = i18n::tr(t);
    const auto size_of = [](ImFont* f, float size, const char* s) { return f->CalcTextSizeA(size, FLT_MAX, 0, s); };
    const float full = size_of(font, px, t).x;
    if (full <= w) { *out = t; return full; }
    const size_t n = strlen(t);
    std::vector<size_t> starts;   // (every character's first byte: a cut never falls inside a utf-8 sequence)
    for (size_t i = 0; i < n; i++)
        if (((unsigned char)t[i] & 0xC0) != 0x80) starts.push_back(i);
    // (the longest prefix that with an ellipsis fits: measured at the boundaries' halves, not one by one, since this
    // runs for every line drawn every frame)
    size_t lo = 0, hi = starts.size();
    while (lo < hi) {
        const size_t mid = (lo + hi + 1) / 2;
        *out = std::string(t, starts[mid - 1]) + "\xE2\x80\xA6";
        if (size_of(font, px, out->c_str()).x <= w) lo = mid; else hi = mid - 1;
    }
    if (!lo) { out->clear(); return 0; }
    *out = std::string(t, starts[lo - 1]) + "\xE2\x80\xA6";
    return size_of(font, px, out->c_str()).x;
}
/// text, its one line fitted to w (an ellipsis when it does not fit)
inline float text_fit(Ctx& c, ImFont* font, float px, ImVec2 p, ImU32 col, const char* t, float w) {
    std::string s;
    const float drawn = fit_text(t, font, px, w, &s);
    if (s.empty()) return 0;
    c.d->AddText(font, px, p, col, s.c_str());   // ((Triforce) translated by fit_text already)
    return drawn;
}
/// text_mid, its one line fitted to w
inline float text_mid_fit(Ctx& c, ImFont* font, float px, float x, float y, ImU32 col, const char* t, float w) {
    std::string s;
    const float drawn = fit_text(t, font, px, w, &s);
    if (s.empty()) return 0;
    c.d->AddText(font, px, ImVec2(x, mid_top(font, px, y)), col, s.c_str());   // ((Triforce) translated by fit_text already)
    return drawn;
}
inline void text_centre(Ctx& c, ImFont* font, float px, ImVec2 p, ImU32 col, const char* t) {
    text(c, font, px, ImVec2(p.x - size_of(font, px, t).x * 0.5f, p.y), col, t);
}
/// Capitals with extra space between the letters (gap in pixels), centred on x
inline void spaced(Ctx& c, ImFont* font, float px, ImVec2 p, ImU32 col, const char* t, float gap) {
    // ((Triforce) a letter at a time, each a whole UTF-8 character: a translated title has accents and other scripts)
    t = i18n::tr(t);
    const auto next = [](const char* q) {
        const char* e = q + 1;
        while (*e && ((unsigned char)*e & 0xC0) == 0x80) e++;
        return e;
    };
    float total = 0;
    for (const char* q = t; *q; q = next(q)) total += font->CalcTextSizeA(px, FLT_MAX, 0, q, next(q)).x + gap;
    float x = p.x - (total - gap) * 0.5f;
    for (const char* q = t; *q; q = next(q)) {
        c.d->AddText(font, px, ImVec2(x, p.y), col, q, next(q));
        x += font->CalcTextSizeA(px, FLT_MAX, 0, q, next(q)).x + gap;
    }
}
/// A soft shadow under a rectangle: layers growing outwards, fading
inline void shadow(Ctx& c, ImVec2 a, ImVec2 b, float spread, float strength, float dy) {
    const int n = 16;
    for (int i = n; i >= 1; i--) {
        const float k = (float)i / n, e = spread * k;
        c.d->AddRectFilled(a - ImVec2(e, e) + ImVec2(0, dy), b + ImVec2(e, e) + ImVec2(0, dy),
                           rgba(0, 0, 0, (int)(255 * strength * (1 - k) * (1 - k) / 3.5f)), e);
    }
}
inline void triangle(Ctx& c, ImVec2 m, float size, int dir, ImU32 col) {   // (dir: 0 left, 1 right, 2 up, 3 down)
    const float a = size * 0.5f, b = size * 0.42f;
    switch (dir) {
    case 0: c.d->AddTriangleFilled(m + ImVec2(b, -a), m + ImVec2(-b, 0), m + ImVec2(b, a), col); break;
    case 1: c.d->AddTriangleFilled(m + ImVec2(-b, -a), m + ImVec2(b, 0), m + ImVec2(-b, a), col); break;
    case 2: c.d->AddTriangleFilled(m + ImVec2(-a, b), m + ImVec2(0, -b), m + ImVec2(a, b), col); break;
    default: c.d->AddTriangleFilled(m + ImVec2(-a, -b), m + ImVec2(a, -b), m + ImVec2(0, b), col); break;
    }
}
inline void diamond(Ctx& c, ImVec2 m, float r, ImU32 col) {
    c.d->AddQuadFilled(m + ImVec2(0, -r), m + ImVec2(r, 0), m + ImVec2(0, r), m + ImVec2(-r, 0), col);
}
/// A divider: a fine faint line with a small flourish of two mirrored curls at its middle (the start-up screen's)
inline void flourish(Ctx& c, float x0, float x1, float y, ImU32 col) {
    const float s = c.s, m = (x0 + x1) * 0.5f, t = std::max(1.0f, 0.8f * s);
    c.d->AddLine(ImVec2(x0, y), ImVec2(m - 30 * s, y), alpha(col, 0.35f), t);
    c.d->AddLine(ImVec2(m + 30 * s, y), ImVec2(x1, y), alpha(col, 0.35f), t);
    for (int side = -1; side <= 1; side += 2) {
        const float k = (float)side;
        c.d->AddBezierCubic(ImVec2(m + k * 4 * s, y), ImVec2(m + k * 11 * s, y - 7 * s), ImVec2(m + k * 21 * s, y - 6 * s),
                            ImVec2(m + k * 19 * s, y), alpha(col, 0.8f), 1.3f * s);
        c.d->AddBezierCubic(ImVec2(m + k * 19 * s, y), ImVec2(m + k * 17 * s, y + 5 * s), ImVec2(m + k * 11 * s, y + 4 * s),
                            ImVec2(m + k * 12 * s, y + 1 * s), alpha(col, 0.8f), 1.3f * s);
    }
    diamond(c, ImVec2(m, y), 2.2f * s, alpha(col, 0.8f));
}
/// A gold fill, lighter at its top (the start-up screen's bar)
inline void gold(Ctx& c, ImVec2 a0, ImVec2 b0) { c.d->AddRectFilledMultiColor(a0, b0, kGoldHi, kGoldHi, kGold, kGold); }

// ---- (Triforce) the game's textures ----
/// A texture over a..b, whole, tinted (flip: mirrored left to right)
inline void image(Ctx& c, const Art* t, ImVec2 a, ImVec2 b, ImU32 col = IM_COL32_WHITE, bool flip = false) {
    if (t) c.d->AddImage(t->tex->GetTexRef(), a, b, ImVec2(flip ? 1.0f : 0.0f, 0), ImVec2(flip ? 0.0f : 1.0f, 1), col);
}
/// A texture over a..b in nine parts, as the game's window panes: its borders (texels: left and right, top and bottom) keep
/// their size, a texel 1.5 layout units; the middle stretches. A rectangle smaller than its borders shrinks them
inline void nine(Ctx& c, const Art* t, ImVec2 a, ImVec2 b, float bx, float by, ImU32 col = IM_COL32_WHITE) {
    if (!t) return;
    const float k = c.s * 0.5f;   // (pixels a texel: 1.5 units)
    float px = bx * k, py = by * k;
    px = std::min(px, (b.x - a.x) * 0.5f), py = std::min(py, (b.y - a.y) * 0.5f);
    const float xs[4] = {a.x, a.x + px, b.x - px, b.x}, ys[4] = {a.y, a.y + py, b.y - py, b.y};
    const float us[4] = {0, bx / t->w, 1 - bx / t->w, 1}, vs[4] = {0, by / t->h, 1 - by / t->h, 1};
    for (int j = 0; j < 3; j++)
        for (int i = 0; i < 3; i++) {
            if (xs[i + 1] <= xs[i] || ys[j + 1] <= ys[j]) continue;
            c.d->AddImage(t->tex->GetTexRef(), ImVec2(xs[i], ys[j]), ImVec2(xs[i + 1], ys[j + 1]), ImVec2(us[i], vs[j]), ImVec2(us[i + 1], vs[j + 1]), col);
        }
}

/// A texture of the game's menu skin for the menu's own drawing (art's; none loaded: the flat fallbacks below)
inline const Art* skin(const char* name) { return art(name); }

/// A row's plate over a..b (what shows of it: the texture's soft rim goes 28 units further out, as the layout's 1880 x 180
/// pane shows 1824 x 124): the game's BtnThinBase plate with its fine edge line; btn: the buttons' frame, with the curls
inline void plate(Ctx& c, ImVec2 a, ImVec2 b, bool sel = false, bool btn = false) {
    const Art* t = skin(btn ? "plate_btn" : sel ? "plate_row_sel" : "plate_row");
    const float m = lu(c, 28);
    if (t) {
        nine(c, t, a - ImVec2(m, m), b + ImVec2(m, m), 180, 56);
        return;
    }
    c.d->AddRectFilled(a, b, kCellName, kRound * c.s);
    c.d->AddRect(a, b, kEdge, kRound * c.s, 0, std::max(1.0f, lu(c, 3)));
}
/// A value's plate over a..b (what shows of it): the game's OptionBtnThinElement, near black under a row's value; on: the
/// orange plate of the value chosen. Its texture's rim is 16 x 14 units outside what shows. (Triforce) The texture as
/// PaOptionBtnL_00's W_Base_01 and W_CheckL_00 colour it (vk_game_tex.h value_plate, value_plate_on), drawn untinted: k its
/// alpha. Before, the grey texture was tinted with the measured colour, so the orange's middle came out darker than the game's
inline void value_plate(Ctx& c, ImVec2 a, ImVec2 b, bool on = false, float k = 1) {
    const ImVec2 m(lu(c, 16.5f), lu(c, 14));
    if (const Art* t = skin(on ? "value_plate_on" : "value_plate")) nine(c, t, a - m, b + m, 200, 28, alpha(IM_COL32_WHITE, k));
    else if (const Art* g = skin("OptionBtnThinElement_00")) nine(c, g, a - m, b + m, 200, 28, alpha(on ? kValueOn : kValue, k));
    else c.d->AddRectFilled(a, b, alpha(on ? kValueOn : kValue, k), lu(c, 4));
}
/// ((Triforce, 11-26) A cursor's glow texture t over a..b (nine's): once, col at base and breathing, with SDR; its two layers
/// hdr with HDR on (c.hdr10: kCursorGlowHdr's note), breathing as much. k: how much of the cursor shows
inline void glow_layers(Ctx& c, const Art* t, ImVec2 a, ImVec2 b, float bx, float by, ImU32 col, float base,
                        const GlowLayer (&hdr)[2], float k) {
    const float s = base + kCursorGlowBreath * c.pulse;
    if (!c.hdr10) {
        nine(c, t, a, b, bx, by, alpha(col, s * k));
        return;
    }
    const float r = s / (base + kCursorGlowBreath * 0.5f) * k;
    for (const GlowLayer& l : hdr) nine(c, t, a, b, bx, by, alpha(l.col, l.a * r));
}
/// The cursor: the game's white hand-drawn frame, its inner edge on a..b, and its blue-white glow outside, which breathes
/// (vk_game_tex.h make_cursor, from OptionBtnThinCursorLine and OptionBtnThinCursorGlow: the layout draws the 640 x 173
/// texture 960 x 260 units, the line's inner edge then a box of 809 x 114). (Triforce) k: how much of it shows, as the
/// game's buttons fade their cursor in and out (focus_anim.h: N_Cursor_00's alpha, the line's and the glow's)
inline void cursor(Ctx& c, ImVec2 a, ImVec2 b, float k = 1) {
    if (k <= 0) return;
    const Art *line = skin("cursor_line"), *glow = skin("cursor_glow");
    const ImVec2 m(lu(c, 75.5f), lu(c, 73));
    if (line && glow) {
        glow_layers(c, glow, a - m, b + m, 150, 80, kCursorGlow, kCursorGlowBase, kCursorGlowHdr, k);
        nine(c, line, a - m, b + m, 150, 80, alpha(kCursor, k));
        return;
    }
    const float t = lu(c, 13);
    for (int i = 4; i >= 1; i--)
        c.d->AddRect(a - ImVec2(t + i * 1.2f * c.s, t + i * 1.2f * c.s), b + ImVec2(t + i * 1.2f * c.s, t + i * 1.2f * c.s), alpha(kCursorGlow, (0.08f + 0.05f * c.pulse) * k),
                     2 * c.s, 2.2f * c.s);
    c.d->AddRect(a - ImVec2(t * 0.5f, t * 0.5f), b + ImVec2(t * 0.5f, t * 0.5f), alpha(kCursor, k), c.s, t);
}
/// (the old name: the selection's outline)
inline void glow(Ctx& c, ImVec2 a0, ImVec2 b0) { cursor(c, a0, b0); }
/// ((Triforce, 11-26) A button's cursor as the game's System list draws its own (PaCommonBtnThin_00: CmnBtnCursorLine_00 and
/// _Glow_00, vk_game_tex.h cmn_cursor_*): its line's inner edge on the plate's edge a..b, the line outside it (the lab's SDR
/// shots: the game's 7 pixels at 1440 lines from the plate's edge outwards; ours sat 4 pixels further in, over the plate's
/// rim), its glow the bluer one. Without those textures the Options rows' cursor, where it was
inline void cmn_cursor(Ctx& c, ImVec2 a, ImVec2 b, float k = 1) {
    if (k <= 0) return;
    const Art *line = skin("cmn_cursor_line"), *glow = skin("cmn_cursor_glow");
    if (!line || !glow) {
        cursor(c, a + ImVec2(lu(c, 8), lu(c, 8)), b - ImVec2(lu(c, 8), lu(c, 8)), k);
        return;
    }
    const ImVec2 m(lu(c, 68.25f), lu(c, 72));   // (the line's inner edge 45.5 and 48 texels in from the texture's edges)
    glow_layers(c, glow, a - m, b + m, 140, 90, kCmnCursorGlow, kCmnCursorGlowBase, kCmnCursorGlowHdr, k);
    nine(c, line, a - m, b + m, 140, 90, alpha(kCursor, k));
}
/// The game's arrow at m, pointing left or right: on its Options screen a plain white triangle, 18 x 22 units
inline void arrow(Ctx& c, ImVec2 m, bool right, ImU32 col = kInk) { triangle(c, m, lu(c, 28), right ? 1 : 0, col); }   // (28: its anti-aliased rim counted)
/// The game's separator across x0..x1 at y: its mark in the middle, a fine line to either side (PaSlideListSeparator: P_DecoMark_00,
/// OptionSeparateMark_00; P_DecoLine_01 and _02, SystemLine_03). col: the layout's tint on the options' column, a dim tan
/// (kSeparator: measured 71,53,32 over 50,36,23; was 104,80,46); (Triforce) the performance overlay asks for its own, the
/// mark's and the lines' (line_col 0: col). (Triforce, options_version 7) The line as NX2navi draws the
/// same texture (its runtime/ui/menu_skin.cpp filigree_art): of its 240 x 43 texels the stroke, 38 to 217, stretched out from
/// the mark, and its end dot, 217 to 232, at its own proportion at the OUTER end, on the rows 14 to 32; the right one as the
/// texture is, the left one mirrored. Before, the whole texture was stretched, its dot smeared at the inner ends by the mark
inline void separator(Ctx& c, float x0, float x1, float y, ImU32 col = kSeparator, ImU32 line_col = 0) {
    const float m = (x0 + x1) * 0.5f, mw = lu(c, 171), mh = lu(c, 60);
    if (!line_col) line_col = col;
    if (const Art* t = skin("OptionSeparateMark_00")) image(c, t, ImVec2(m - mw, y - mh), ImVec2(m + mw, y + mh), col);
    else diamond(c, ImVec2(m, y), lu(c, 14), col);
    const Art* line = skin("SystemLine_03");
    const float gap = lu(c, 145);   // (the mark's ink, 28 to 200 of its 228 texels, and a little room)
    if (line && line->w > 232 && line->h > 32) {
        const float tx = lu(c, 1.5f), top = y - 9 * tx, bot = y + 9 * tx, dot = 15 * tx;   // (a texel: 1.5 units)
        const float u0 = 38 / line->w, u1 = 217 / line->w, u2 = 232 / line->w, v0 = 14 / line->h, v1 = 32 / line->h;
        if (x1 - dot > m + gap) {
            const auto t = line->tex->GetTexRef();
            c.d->AddImage(t, ImVec2(m + gap, top), ImVec2(x1 - dot, bot), ImVec2(u0, v0), ImVec2(u1, v1), line_col);
            c.d->AddImage(t, ImVec2(x1 - dot, top), ImVec2(x1, bot), ImVec2(u1, v0), ImVec2(u2, v1), line_col);
            c.d->AddImage(t, ImVec2(x0 + dot, top), ImVec2(m - gap, bot), ImVec2(u1, v0), ImVec2(u0, v1), line_col);
            c.d->AddImage(t, ImVec2(x0, top), ImVec2(x0 + dot, bot), ImVec2(u2, v0), ImVec2(u1, v1), line_col);
        }
    } else if (line) {   // (a texture of another shape: whole, as before)
        const float lh = lu(c, 32);
        image(c, line, ImVec2(x0, y - lh), ImVec2(m - gap, y + lh), line_col, false);
        image(c, line, ImVec2(m + gap, y - lh), ImVec2(x1, y + lh), line_col, true);
    } else {
        c.d->AddLine(ImVec2(x0, y), ImVec2(m - gap, y), line_col, std::max(1.0f, lu(c, 3)));
        c.d->AddLine(ImVec2(m + gap, y), ImVec2(x1, y), line_col, std::max(1.0f, lu(c, 3)));
    }
}
/// (Triforce, options_version 7) A group's heading in a list of rows, a row's room a..b: the game's separator across its top
/// part, as PaSlideListSeparator parts the game's lists, and the group's title under it, in gold at the rows' names' place
/// (name_x), as the Debug tab's headings and NX2navi's opt_group: the filigree, then the title
inline void heading(Ctx& c, ImVec2 a, ImVec2 b, float name_x, const char* title) {
    const float h = b.y - a.y;
    separator(c, a.x + lu(c, 40), b.x - lu(c, 40), a.y + h * 0.24f);
    text_mid(c, c.f.heading, 20 * c.s, name_x, a.y + h * 0.80f, kGoldHi, title);
}

// ---- the button prompts: the game's own icons (its External font), or the keys' caps ----
// ((Triforce) kClear: Del, or Ctx's clear_* on a pad; (11-26) kApply: the options' Apply, Ctx's key_apply and apply_*)
enum Glyph { kUpDown, kLeftRight, kTabs, kConfirm, kBack, kKey, kClear, kApply };
struct Prompt {
    Glyph g;
    const char* what;
    const char* key = nullptr;   // (kKey: a key's name, shown with the keys and with a controller alike)
};
// (the game's icon font: the Switch's buttons' code points, StaticMsg/GuideKeyIcon.msbt; the host's font points each at the
// icon of the pad input bound to it, host/prompts.c)
constexpr const char *kIconA = "\xEE\x81\x80", *kIconB = "\xEE\x81\x81", *kIconX = "\xEE\x81\x82", *kIconY = "\xEE\x81\x83", *kIconL = "\xEE\x81\x84", *kIconR = "\xEE\x81\x85",
                     *kIconZL = "\xEE\x81\x86", *kIconZR = "\xEE\x81\x87",
                     *kIconUpDown = "\xEE\x81\xA4", *kIconLeftRight = "\xEE\x81\xA5";
/// One prompt's icon at p (its left; the line's middle my); its width. draw false: measured only
inline float glyph(Ctx& c, float my, float x, const Prompt& pr, bool draw) {
    const float hh = lu(c, 62), kpx = lu(c, 42), gap = lu(c, 8);
    auto key = [&](float kx, const char* label) {   // (a key's cap: white, its name dark, as the icons are)
        const float w = std::max(hh, size_of(c.f.strong, kpx, label).x + lu(c, 30));
        if (draw) {
            c.d->AddRectFilled(ImVec2(kx, my - hh * 0.5f), ImVec2(kx + w, my + hh * 0.5f), kInk, lu(c, 14));
            text_mid_centre(c, c.f.strong, kpx, kx + w * 0.5f, my, rgba(40, 30, 20), label);
        }
        return w;
    };
    if (pr.g == kKey) return key(x, pr.key);
    if (pr.g == kClear && !c.pad) return key(x, "Del");
    if (pr.g == kClear && (!c.f.glyph || !c.clear_icon)) return key(x, c.clear_name);
    if (pr.g == kApply && !c.pad) return key(x, c.key_apply);   // ((Triforce, 11-26))
    if (pr.g == kApply && (!c.f.glyph || !c.apply_icon)) return key(x, c.apply_name);
    if (!c.pad || !c.f.glyph) {
        if (c.pad) {   // (a controller, and no icon font: the buttons by name)
            switch (pr.g) {
            case kUpDown: return key(x, "D-pad");
            case kLeftRight: return key(x, "D-pad");
            case kTabs: return key(x, "L") + gap + key(x + key(x, "L") + gap, "R");
            case kConfirm: return key(x, "A");
            default: return key(x, "B");
            }
        }
        switch (pr.g) {
        case kUpDown: {
            const float w = key(x, "\xE2\x86\x91");   // (the arrows: drawn below, the fonts have none)
            (void)w;
            if (draw) {
                c.d->AddRectFilled(ImVec2(x, my - hh * 0.5f), ImVec2(x + hh, my + hh * 0.5f), kInk, lu(c, 14));
                c.d->AddRectFilled(ImVec2(x + hh + gap, my - hh * 0.5f), ImVec2(x + 2 * hh + gap, my + hh * 0.5f), kInk, lu(c, 14));
                triangle(c, ImVec2(x + hh * 0.5f, my), lu(c, 26), 2, rgba(40, 30, 20));
                triangle(c, ImVec2(x + hh * 1.5f + gap, my), lu(c, 26), 3, rgba(40, 30, 20));
            }
            return 2 * hh + gap;
        }
        case kLeftRight: {
            if (draw) {
                c.d->AddRectFilled(ImVec2(x, my - hh * 0.5f), ImVec2(x + hh, my + hh * 0.5f), kInk, lu(c, 14));
                c.d->AddRectFilled(ImVec2(x + hh + gap, my - hh * 0.5f), ImVec2(x + 2 * hh + gap, my + hh * 0.5f), kInk, lu(c, 14));
                triangle(c, ImVec2(x + hh * 0.5f, my), lu(c, 26), 0, rgba(40, 30, 20));
                triangle(c, ImVec2(x + hh * 1.5f + gap, my), lu(c, 26), 1, rgba(40, 30, 20));
            }
            return 2 * hh + gap;
        }
        case kTabs: {
            const float w = key(x, c.key_tab_l);
            return w + gap + key(x + w + gap, c.key_tab_r);
        }
        case kConfirm: return key(x, "Enter");
        default: return key(x, c.key_back);
        }
    }
    // (the game's icons: PaGuideKey's T_Icon, the External font at 102 units)
    const float px = lu(c, 102);
    auto icon = [&](float ix, const char* code) {
        const ImVec2 sz = size_of(c.f.glyph, px, code);
        if (draw) c.d->AddText(c.f.glyph, px, ImVec2(ix, my - sz.y * 0.5f + lu(c, 2)), kInk, code);
        return sz.x;
    };
    switch (pr.g) {
    case kUpDown: return icon(x, kIconUpDown);
    case kLeftRight: return icon(x, kIconLeftRight);
    case kTabs: {
        const float w = icon(x, kIconL);
        return w + lu(c, 4) + icon(x + w + lu(c, 4), kIconR);
    }
    case kConfirm: return icon(x, kIconA);
    case kClear: return icon(x, c.clear_icon);
    case kApply: return icon(x, c.apply_icon);
    default: return icon(x, kIconB);
    }
}
/// The prompts from x on, the label before its icon as the game's own (PaGuideKey: the label 48 units): their width (draw
/// false: measured only)
inline float prompts(Ctx& c, float x, float my, const Prompt* list, int n, bool draw, float* spans = nullptr) {
    const float px = lu(c, 48 * kType), x0 = x, gap = lu(c, 20), between = lu(c, 76);
    for (int i = 0; i < n; i++) {
        if (spans) spans[2 * i] = x;   // ((Triforce, 11-26) where each prompt is, its label to its icon: for the mouse)
        if (draw) text_mid(c, c.f.body, px, x, my, kInk, list[i].what);
        x += size_of(c.f.body, px, list[i].what).x + gap;
        x += glyph(c, my, x, list[i], draw);
        if (spans) spans[2 * i + 1] = x;
        x += between;
    }
    return n ? x - x0 - between : 0;
}
/// The prompt strip's top: the same at any prompts (the menu lays out above it before it draws the strip, last, on top)
inline float prompt_bar_top(const Ctx& c) { return at(c, 0, -1080 + 160).y; }
/// The prompts at the bottom right, as the System screens' guides: the dark band fading to the left (SystemGuideBase), the
/// labels and icons ending 80 units from the right edge, their middle 62 units up; its top (prompt_bar_top). Prompts wider
/// than the window take smaller ones. ((Triforce, 11-26) spans: each prompt's left and right, 2 n of them, for the mouse)
inline float prompt_bar(Ctx& c, const Prompt* list, int n, float* spans = nullptr) {
    // ((Triforce, 11-25) a window narrower than 16:9 is the whole column, and the grid's right edge is past it: the prompts
    // end 80 units inside the window then, as on 16:9 (at 5:4 the last ones were off the screen))
    const float my = at(c, 0, -1018).y, right = std::min(at(c, 1840, 0).x, c.w - lu(c, 80));
    Ctx k = c;
    const float room = c.w - lu(c, 160), full = prompts(c, 0, my, list, n, false);
    if (full > room) k.s = c.s * room / full;
    const float pw = prompts(k, 0, my, list, n, false);
    const float band0 = std::max(0.0f, right - pw - lu(c, 300)), top = prompt_bar_top(c);
    // ((Triforce, 11-20) over the game's panes the plate goes on to where the game's own band ends (guides_x1: past the
    // column's right edge on a picture wider than the grid). The lab's check 3 of 26670c0: "a plain strip of the game's
    // footer band shows to the right of our guides", 75 px in the 1600 x 900 window, 155 px in fullscreen 3440 x 1440. Past
    // the column the band's texture goes on as its right end is (its edge texels, not stretched): inside it, as it was)
    const float x1 = c.over_game ? std::max(c.w, c.guides_x1) : c.w, past = c.w + lu(c, 4);
    if (c.over_game)   // (the game's own guides are under it: its band's dark, whole, from where they begin)
        c.d->AddRectFilled(ImVec2(std::min(band0 + lu(c, 260), at(c, 1000, 0).x), top + lu(c, 26)), ImVec2(x1, c.h), rgba(24, 22, 12));
    if (const Art* t = skin("SystemGuideBase_00")) {
        image(c, t, ImVec2(band0, top), ImVec2(past, c.h), rgba(0, 0, 0, 215), true);
        const float u = 0.5f / std::max(1.0f, (float)t->w);   // (flipped: the texture's left edge is the band's right end)
        if (x1 > past) c.d->AddImage(t->tex->GetTexRef(), ImVec2(past, top), ImVec2(x1, c.h), ImVec2(u, 0), ImVec2(u, 1), rgba(0, 0, 0, 215));
    } else {
        c.d->AddRectFilledMultiColor(ImVec2(band0, top), ImVec2(c.w, c.h), alpha(kBar, 0), kBar, kBar, alpha(kBar, 0));
        if (x1 > c.w) c.d->AddRectFilled(ImVec2(c.w, top), ImVec2(x1, c.h), kBar);
    }
    prompts(k, right - pw, my, list, n, true, spans);
    return top;
}
/// The System screens' header across the top (SystemHeader_00: 200 units high, the picture's ragged lower edge and the
/// shadow under it), its title in the middle when there is one (the "Special" font, 54 units, 90 units down)
inline void banner(Ctx& c, float /*hh*/, const char* title = nullptr) {
    const ImVec2 a = at(c, -1920, 1080), b = at(c, 1920, 880);
    c.d->AddRectFilledMultiColor(ImVec2(a.x, b.y - lu(c, 10)), ImVec2(b.x, b.y + lu(c, 46)), rgba(0, 0, 0, 150), rgba(0, 0, 0, 150), rgba(0, 0, 0, 0),
                                 rgba(0, 0, 0, 0));   // (P_UpSh: the shadow it casts)
    if (const Art* t = skin("SystemHeader_00")) image(c, t, a, b);
    else {
        c.d->AddRectFilledMultiColor(a, ImVec2(b.x, b.y - lu(c, 14)), kBannerTop, kBannerTop, kBanner, kBanner);
        c.d->AddRectFilled(ImVec2(a.x, b.y - lu(c, 14)), ImVec2(b.x, b.y - lu(c, 8)), kBannerEdge);
    }
    if (title) text_mid_centre(c, c.f.strong, lu(c, 54 * kType), c.w * 0.5f, at(c, 0, 990).y, kBannerInk, title);
}
/// The header's height as the pages lay out under it
inline float banner_height(const Ctx& c) { return lu(c, 200); }
/// The System screens' dark column from x0 to x1 (pixels), the whole height: SystemBg_05, its soft edges. (Triforce) As
/// SystemOption_00 draws it, P_OptionBg_00: the texture whole over 2240 x 5000 units, its middle 1240 up (so its foot, the
/// soft edge, at 1260 down: just off the screen), seen through S_Scissor_00, 2200 wide about the same middle. Before it was
/// nine parts over the window's height. inner (inside the game's own Options screen, whose column is the same, under it):
/// only the texture's opaque middle, texels 60 to 1380 of its 1440 each way, which covers the game's own list under our rows
/// and leaves its column's soft edges single, the game's own: drawn whole, those edges would be darkened twice
inline void column_bg(Ctx& c, float x0, float x1, bool inner = false) {
    const Art* t = skin("SystemBg_05");
    if (!t) {
        c.d->AddRectFilled(ImVec2(x0 + lu(c, 30), 0), ImVec2(x1 - lu(c, 30), c.h), kColumn);
        return;
    }
    const float top = at(c, 0, 1240 + 2500).y, bottom = at(c, 0, 1240 - 2500).y, cut = lu(c, 20);
    ImVec2 clip0(x0 + cut, 0), clip1(x1 - cut, c.h);
    if (inner) {
        const float in0 = 60.0f / 1440, in1 = 1380.0f / 1440;
        clip0.x = x0 + (x1 - x0) * in0, clip1.x = x0 + (x1 - x0) * in1;
        clip1.y = std::min(c.h, top + (bottom - top) * in1);
    }
    c.d->PushClipRect(clip0, clip1, true);
    image(c, t, ImVec2(x0, top), ImVec2(x1, bottom));
    c.d->PopClipRect();
    // (inner: the opaque middle ends a little above the screen's foot (texel 1380 is about 1420 of 1440 lines), and the game's
    // own list goes on under it to the foot: its row there showed under every tab of ours, wherever the list was scrolled.
    // The strip below is covered with the last opaque texels of the middle, stretched down: the column's own colour, once)
    if (inner && clip1.y < c.h) {
        c.d->PushClipRect(ImVec2(clip0.x, clip1.y), ImVec2(clip1.x, c.h), true);
        c.d->AddImage(t->tex->GetTexRef(), ImVec2(x0, clip1.y), ImVec2(x1, c.h), ImVec2(0, 1370.0f / 1440), ImVec2(1, 1380.0f / 1440));
        c.d->PopClipRect();
    }
}
/// (Triforce) The System screens' background over the game, where the game draws none under the menu (the menu opened
/// over play, not inside the game's Options screen): SystemBG_00's noise and its shade over the whole window (the noise's
/// tiles as square as on a 16:9 screen). Its capture of the scene, blurred by the game's filter, is the game's own picture
/// here, as it is. False without the two textures (an older romfs): the caller dims the window flat, as before
inline bool system_bg(Ctx& c) {
    const Art *shade = skin("SystemBgSh_00"), *noise = skin("DecoNoise_00");
    if (!shade || !noise || c.w <= 0 || c.h <= 0) return false;
    const float th = c.h / 8, tw = std::floor(c.h * 16.0f / 9.0f + 0.5f) / 8;
    for (float y = 0; y < c.h; y += th)
        for (float x = 0; x < c.w; x += tw) image(c, noise, ImVec2(x, y), ImVec2(x + tw, y + th), alpha(kBgNoise, kNoiseAlpha / 255.0f));
    image(c, shade, ImVec2(0, 0), ImVec2(c.w, c.h), rgba(0, 0, 0, kShadeAlpha));
    return true;
}
/// A box (the help, a question): the game's caption plate (SystemCaptionBg_00). (Triforce) opacity: under 1, the plate lets
/// the rest of what is behind it through (the performance overlay's); the plain plate's edge line stays whole
inline void box(Ctx& c, ImVec2 a, ImVec2 b, float opacity = 1) {
    const float m = lu(c, 82);   // (the plate's own soft rim: the layout's 1800 x 640 pane shows 476 units of height)
    if (const Art* t = skin("SystemCaptionBg_00")) nine(c, t, a - ImVec2(m, m), b + ImVec2(m, m), 133, 133, alpha(IM_COL32_WHITE, opacity));
    else {
        shadow(c, a, b, 18 * c.s, 0.8f * opacity, 4 * c.s);
        c.d->AddRectFilled(a, b, alpha(kBox, opacity), kRound * 1.5f * c.s);
        c.d->AddRect(a, b, kBoxEdge, kRound * 1.5f * c.s, 0, 1.5f * c.s);
    }
}
/// A button as the game's own (PaCommonBtnThin: the plate with the curls at its corners, 672 x 144 units of it showing, its
/// text 54 units, the cursor round it when chosen)
/// (Triforce) focus: how much of its cursor shows, 0 to 1, as the game's buttons fade it in and out (focus_anim.h Focus)
inline void button(Ctx& c, ImVec2 a0, ImVec2 b0, const char* label, float focus) {
    plate(c, a0, b0, false, true);
    text_mid_centre(c, c.f.body, lu(c, 54 * kType), (a0.x + b0.x) * 0.5f, (a0.y + b0.y) * 0.5f - lu(c, 2), kInk, label);
    if (focus > 0) cmn_cursor(c, a0, b0, focus);   // ((Triforce, 11-26) the game's System list's own cursor, outside the plate's edge)
}
inline void button(Ctx& c, ImVec2 a0, ImVec2 b0, const char* label, bool sel) { button(c, a0, b0, label, sel ? 1.0f : 0.0f); }

} // namespace mkwvk::ui
