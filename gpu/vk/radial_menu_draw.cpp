// (Triforce, the radial menus) The radial menus' overlay (radial_menu_draw.h), after the contribution's drawing in vk_menu.cpp
// (against v0.6.0), in a file of its own: vk_menu.cpp only asks whether it shows and has it drawn.
//
// A radial menu (radial_menu.cpp radial_menu_open: in place of the game's item bar, L or R held in play), around the middle
// of the window, slot 0 up and clockwise (kind 1 the gear, 2 the items): each slot the game's icon of what it holds, empty
// when the save does not own it; the slot the stick is held toward lit, what its release equips large in the middle, its
// name under the disc. The icons come from the player's game files: each decoded once on a worker, its texture made here at
// its first drawing and kept for the run.
//
// The D-pad's items (an Assignable D-Pad, radial_menu.h) around the game's HUD D-pad, whose own icons are off, where the
// game puts its own (the HUD's D-pad, 1280x720: its middle at 96,164, an icon 40 wide 40 from it; the HUD scales with the
// picture's height, from its left: the middle 16:9 of an ultrawide window, or the window's left with Ultrawide's HUD at the
// edges (opts.wide_hud). HUD placement's Custom is not followed). With a radial menu open the game's D-pad is drawn again
// under them, as the HUD behind is blurred by the pause.
#define IMGUI_DEFINE_MATH_OPERATORS   // (vk_ui.h's ImVec2 arithmetic: before imgui.h, whoever includes it first)
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

#include "vk_ui.h"
#include "imgui_internal.h"   // (RegisterUserTexture: the icons)
#include "game_assets.h"
#include "radial_menu.h"
#include "radial_menu_draw.h"
#include "vk_internal.h"
#include "vk_menu.h"

namespace mkwvk {
namespace {

struct WheelIcon {
    std::string file, tex;
    bool gray = false;   // (without colour: a gear Link's age cannot wear, as the game's Equipment page shows it)
    std::atomic<int> state{0};   // (0 waiting for the worker, 1 decoded, 2 not in the files)
    uint8_t* rgba = nullptr;
    uint32_t w = 0, h = 0;
    ImTextureData* t = nullptr;
};
std::deque<WheelIcon> wheel_icons;   // (the render thread alone adds; a deque keeps each one where it is)
std::atomic<bool> wheel_worker{false};
std::mutex wheel_icons_mu;   // (the worker's walk and the render thread's adds)

void wheel_decode() {
    for (;;) {
        WheelIcon* todo = nullptr;
        {
            std::lock_guard<std::mutex> lk(wheel_icons_mu);
            for (WheelIcon& ic : wheel_icons)
                if (ic.state.load(std::memory_order_acquire) == 0) {
                    todo = &ic;
                    break;
                }
            if (!todo) {   // (under the lock: an icon added after this walk finds the worker gone and starts another)
                wheel_worker.store(false, std::memory_order_release);
                return;
            }
        }
        size_t n = 0;
        uint8_t* bntx = game_asset_load(todo->file.c_str(), &n);
        const int ok = bntx && game_asset_texture(bntx, n, todo->tex.c_str(), &todo->rgba, &todo->w, &todo->h);
        free(bntx);
        if (ok && todo->gray)   // (its light alone, a little dimmed; its alpha kept)
            for (size_t i = 0, px = (size_t)todo->w * todo->h; i < px; i++) {
                uint8_t* q = todo->rgba + 4 * i;
                const uint8_t l = (uint8_t)((q[0] * 77 + q[1] * 150 + q[2] * 29) * 0.8f / 256);
                q[0] = q[1] = q[2] = l;
            }
        if (!ok) logf("radial menus: icon %s of %s not decoded", todo->tex.c_str(), todo->file.c_str());
        todo->state.store(ok ? 1 : 2, std::memory_order_release);
    }
}

/// An icon's texture, nullptr until it is there (or when the files do not have it)
ImTextureData* wheel_icon(const RadialMenuTex& ic) {
    if (!ic.file[0] || !ic.tex[0]) return nullptr;
    WheelIcon* found = nullptr;
    for (WheelIcon& w : wheel_icons)
        if (w.file == ic.file && w.tex == ic.tex && w.gray == (ic.gray != 0)) found = &w;
    if (!found) {
        if (wheel_icons.size() >= 160) return nullptr;
        std::lock_guard<std::mutex> lk(wheel_icons_mu);
        WheelIcon& w = wheel_icons.emplace_back();
        w.file = ic.file, w.tex = ic.tex, w.gray = ic.gray != 0;
        found = &w;
    }
    const int st = found->state.load(std::memory_order_acquire);
    if (st == 0) {
        std::lock_guard<std::mutex> lk(wheel_icons_mu);
        bool idle = false;
        if (wheel_worker.compare_exchange_strong(idle, true)) std::thread(wheel_decode).detach();
        return nullptr;
    }
    if (st != 1) return nullptr;
    if (!found->t && found->rgba) {
        ImTextureData* t = IM_NEW(ImTextureData)();
        t->Create(ImTextureFormat_RGBA32, (int)found->w, (int)found->h);
        memcpy(t->GetPixels(), found->rgba, (size_t)found->w * found->h * 4);
        t->UseColors = true;
        ImGui::RegisterUserTexture(t);
        found->t = t;
        free(found->rgba), found->rgba = nullptr;
    }
    return found->t;
}

/// a count, size high, centred on c or (corner) with its bottom right at c, outlined so it reads over any icon: green full
/// (max known), yellow at a quarter of the max or less, red none, white otherwise
void wheel_count(ui::Ctx& c, int n, int max, ImVec2 at, float size, bool corner) {
    if (n < 0) return;
    ImFont* font = c.f.strong ? c.f.strong : c.f.body;
    if (!font) return;
    char text[16];
    snprintf(text, sizeof text, "%d", n);
    const ImVec2 ts = ui::size_of(font, size, text);
    const ImVec2 p = corner ? ImVec2(at.x - ts.x, at.y - ts.y + size * 0.1f) : ImVec2(at.x - ts.x * 0.5f, at.y - ts.y * 0.5f);
    const float o = std::max(1.0f, size * 0.07f);
    for (int dx = -1; dx <= 1; dx++)
        for (int dy = -1; dy <= 1; dy++)
            if (dx || dy) c.d->AddText(font, size, ImVec2(p.x + dx * o, p.y + dy * o), ui::rgba(0, 0, 0, 230), text);
    const ImU32 col = n <= 0 ? ui::rgba(255, 110, 90) : max > 0 && n >= max ? ui::rgba(120, 255, 120)
                      : max > 0 && n * 4 <= max ? ui::rgba(255, 225, 80) : ui::rgba(255, 255, 255);
    c.d->AddText(font, size, p, col, text);
}
/// a slot's icon centred on p, size wide, and the adult's arrows in a row along its bottom (the one in use framed)
void wheel_slot_icon(ui::Ctx& c, const RadialMenuSlot& s, ImVec2 p, float size) {
    const float h = size * 0.5f;
    if (ImTextureData* t = wheel_icon(s.main)) c.d->AddImage(t->GetTexRef(), ImVec2(p.x - h, p.y - h), ImVec2(p.x + h, p.y + h));
    if (!s.minis || s.mini_selected < 0) return;
    const float m = size * 0.3f, gap = m * 0.08f, row = s.minis * m + (s.minis - 1) * gap;
    float x = p.x - row * 0.5f;
    const float y = p.y + h - m * 0.75f;
    for (int i = 0; i < s.minis; i++, x += m + gap) {
        if (ImTextureData* t = wheel_icon(s.mini[i])) c.d->AddImage(t->GetTexRef(), ImVec2(x, y), ImVec2(x + m, y + m));
        wheel_count(c, s.mini_count[i], s.mini_max[i], ImVec2(x + m, y + m), m * 0.36f, true);
        if (i == s.mini_selected) c.d->AddRect(ImVec2(x - 1, y - 1), ImVec2(x + m + 1, y + m + 1), ui::rgba(255, 255, 255), 0, 0, 2.0f);
    }
}

void draw_radial_menu(ui::Ctx& c, int kind, int picked) {
    const int n = radial_menu_slots(kind);
    if (n <= 0) return;
    const ImVec2 mid(c.w * 0.5f, c.h * 0.5f);
    const float R = 0.36f * std::min(c.w, c.h), r = 0.34f * R, pi = 3.14159265f, step = 2 * pi / n;
    // (the item radial menu's first slot centred at the top; the gear's a half slot on: a third's edge at the top, its swords,
    // tunics and shields three thirds)
    const float turn = kind == RADIAL_MENU_GEAR ? 0.5f : 0.0f;
    c.d->AddCircleFilled(mid, R, ui::rgba(24, 18, 12, 235), 96);
    const auto at = [&](float a, float rad) { return ImVec2(mid.x + std::sin(a) * rad, mid.y - std::cos(a) * rad); };
    // (each slot's icon as large as fits between its lines and the rings)
    const float ring = 0.5f * (R + r), chord = 2 * ring * std::sin(step * 0.5f);
    const float icon = 0.92f * std::min(chord, R - r);
    RadialMenuSlot s;
    int fly_dir, fly_kind = 0, fly_slot = -1, fly_layout;
    float fly_x, fly_y, fly_t;
    if (!radial_menu_dpad_fly(&fly_dir, &fly_kind, &fly_slot, &fly_layout, &fly_x, &fly_y, &fly_t) || fly_kind != kind) fly_slot = -1;
    // (the picked slot's icons kept from frame to frame: a ZL/ZR swap turns each from where it was to its new place, half a
    // circle about their midpoint (clockwise to a later variant, counter-clockwise to an earlier), growing or shrinking on the
    // way)
    struct Placed {
        RadialMenuTex tex;
        ImVec2 p;
        float size;
    };
    static Placed last[4], from[4];
    static int last_n = 0, last_kind = 0, last_slot = -1, from_n = 0;
    static uint64_t from_id = 0;
    for (int i = 0; i < n; i++) {
        const float a0 = (i - 0.5f + turn) * step, a1 = (i + 0.5f + turn) * step, ai = (i + turn) * step;
        if (i == picked) {   // (one path, one fill: no seams between pieces)
            for (int k = 0; k <= 12; k++) c.d->PathLineTo(at(a0 + (a1 - a0) * k / 12, R - 2));
            for (int k = 12; k >= 0; k--) c.d->PathLineTo(at(a0 + (a1 - a0) * k / 12, r));
            c.d->PathFillConcave(ui::rgba(150, 112, 50, 235));
        }
        c.d->AddLine(at(a0, r), at(a0, R), ui::kGold, kind == RADIAL_MENU_GEAR && i % 3 == 0 ? 4.0f : 2.0f);
        // (its count between the icon and the inner ring, its variants by the outer one; none while it flies to the D-pad)
        if (i == fly_slot || !radial_menu_slot(kind, i, &s)) continue;
        ImVec2 spot = at(ai, ring);
        float st;
        if (radial_menu_shake(kind, i, &st))   // (a refused put: shaken side to side, dying out, as the pause menu does)
            spot.x += std::sin(st * 6 * 2 * pi) * (1 - st) * icon * 0.12f;
        Placed now_at[4];
        int now_n = 0;
        const bool minis_out = s.minis && s.mini_selected < 0;
        const float m = icon * 0.42f, out = 0.5f * (ring + icon * 0.5f + R), spread = m * 1.1f / out;
        if (i == picked && minis_out) {
            now_at[now_n++] = {s.main, spot, icon};
            for (int k = 0; k < s.minis && now_n < 4; k++)
                now_at[now_n++] = {s.mini[k], at(ai + (k - 0.5f * (s.minis - 1)) * spread, out), m};
        }
        float sw_t = 0;
        uint64_t sw_id = 0;
        int sw_cw = 0;
        bool turning = false;
        if (i == picked && now_n && radial_menu_swap_anim(kind, i, &sw_t, &sw_id, &sw_cw)) {
            if (sw_id != from_id) {
                from_id = sw_id, from_n = last_kind == kind && last_slot == i ? last_n : 0;
                for (int k = 0; k < from_n; k++) from[k] = last[k];
            }
            turning = from_n > 0;
        }
        if (turning) {
            const float e = sw_t * sw_t * (3 - 2 * sw_t), th = (sw_cw ? -e : e) * pi;
            for (int k = 0; k < now_n; k++) {
                const Placed& b = now_at[k];
                ImVec2 p = b.p;
                float size = b.size;
                for (int j = 0; j < from_n; j++) {
                    if (strcmp(from[j].tex.file, b.tex.file) || strcmp(from[j].tex.tex, b.tex.tex)) continue;
                    const ImVec2 o((from[j].p.x + b.p.x) * 0.5f, (from[j].p.y + b.p.y) * 0.5f);
                    const float vx = from[j].p.x - o.x, vy = from[j].p.y - o.y;
                    p = ImVec2(o.x + vx * std::cos(th) + vy * std::sin(th), o.y - vx * std::sin(th) + vy * std::cos(th));
                    size = from[j].size + (b.size - from[j].size) * e;
                    break;
                }
                if (ImTextureData* t = wheel_icon(b.tex))
                    c.d->AddImage(t->GetTexRef(), ImVec2(p.x - size * 0.5f, p.y - size * 0.5f), ImVec2(p.x + size * 0.5f, p.y + size * 0.5f));
            }
        } else {
            wheel_slot_icon(c, s, spot, icon);
            wheel_count(c, s.count, s.max, at(ai, 0.5f * (r + ring - icon * 0.5f)), icon * 0.28f, false);
            if (minis_out)
                for (int k = 0; k < s.minis; k++) {
                    const ImVec2 p = at(ai + (k - 0.5f * (s.minis - 1)) * spread, out);
                    if (ImTextureData* t = wheel_icon(s.mini[k]))
                        c.d->AddImage(t->GetTexRef(), ImVec2(p.x - m * 0.5f, p.y - m * 0.5f), ImVec2(p.x + m * 0.5f, p.y + m * 0.5f));
                    wheel_count(c, s.mini_count[k], s.mini_max[k], ImVec2(p.x + m * 0.5f, p.y + m * 0.5f), m * 0.36f, true);
                }
        }
        if (i == picked) {
            last_kind = kind, last_slot = i, last_n = now_n;
            for (int k = 0; k < now_n; k++) last[k] = now_at[k];
        }
    }
    c.d->AddCircle(mid, R - 1, ui::kGold, 96, 3.0f);
    c.d->AddCircle(mid, r, ui::kGold, 64, 2.0f);
    if (picked < 0 || !radial_menu_slot(kind, picked, &s)) return;
    const bool swap = radial_menu_can_swap(kind, picked);
    {   // (the middle: only what the release equips; raised and smaller while ZR can swap, for its prompt under it)
        RadialMenuSlot only{};
        only.main = s.now, only.count = -1;
        wheel_slot_icon(c, only, swap ? ImVec2(mid.x, mid.y - 0.22f * r) : mid, swap ? 1.05f * r : 1.35f * r);
    }
    if (swap) {   // (ZL/ZR's icons, the swap arrows under them, then "Swap")
        const float k = 0.7f;   // (the prompt's size; its parts keep their proportions, "Swap" stays at the bottom)
        float y = mid.y + (0.8f - k * 0.42f) * r;
        ImFont* slash_font = c.f.strong ? c.f.strong : c.f.body;
        if (c.f.glyph && slash_font) {
            const float px = k * 0.42f * r, spx = k * 0.3f * r;
            const ImVec2 zl = ui::size_of(c.f.glyph, px, ui::kIconZL), zr = ui::size_of(c.f.glyph, px, ui::kIconZR),
                         sl = ui::size_of(slash_font, spx, "/");
            float x = mid.x - (zl.x + sl.x + zr.x) * 0.5f;
            c.d->AddText(c.f.glyph, px, ImVec2(x, y - zl.y * 0.5f), ui::kInk, ui::kIconZL), x += zl.x;
            ui::text_mid(c, slash_font, spx, x, y, ui::kInk, "/"), x += sl.x;
            c.d->AddText(c.f.glyph, px, ImVec2(x, y - zr.y * 0.5f), ui::kInk, ui::kIconZR);
        } else if (slash_font) {
            ui::text_mid_centre(c, slash_font, k * 0.24f * r, mid.x, y, ui::kInk, "ZL/ZR");
        }
        y = mid.y + (0.8f - k * 0.18f) * r;
        const float hw = k * 0.17f * r, gap = k * 0.05f * r, head = k * 0.07f * r, th = std::max(1.5f, k * 0.03f * r);
        c.d->AddLine(ImVec2(mid.x - hw, y - gap), ImVec2(mid.x + hw - head, y - gap), ui::kInk, th);
        c.d->AddTriangleFilled(ImVec2(mid.x + hw, y - gap), ImVec2(mid.x + hw - head, y - gap - head * 0.6f),
                               ImVec2(mid.x + hw - head, y - gap + head * 0.6f), ui::kInk);
        c.d->AddLine(ImVec2(mid.x + hw, y + gap), ImVec2(mid.x - hw + head, y + gap), ui::kInk, th);
        c.d->AddTriangleFilled(ImVec2(mid.x - hw, y + gap), ImVec2(mid.x - hw + head, y + gap + head * 0.6f),
                               ImVec2(mid.x - hw + head, y + gap - head * 0.6f), ui::kInk);
        if (ImFont* f = c.f.body ? c.f.body : c.f.strong) ui::text_mid_centre(c, f, k * 0.15f * r, mid.x, mid.y + 0.8f * r, ui::kInk, "Swap");
    }
    ImFont* font = c.f.body ? c.f.body : c.f.strong;
    if (!s.label || !font) return;
    // (the name on a small box under the disc, as the game names the item under its own bar)
    const float px = 20 * c.s;
    const ImVec2 ts = ui::size_of(font, px, s.label);
    const float padx = 14 * c.s, pady = 7 * c.s;
    const ImVec2 a(mid.x - ts.x * 0.5f - padx, mid.y + R + 8 * c.s), b(mid.x + ts.x * 0.5f + padx, a.y + ts.y + 2 * pady);
    ui::box(c, a, b, 0.9f);
    c.d->AddText(font, px, ImVec2(a.x + padx, a.y + pady), ui::kInk, s.label);
}

/// A radial menu's slot's place and its icon's size (draw_radial_menu's)
ImVec2 radial_slot_at(const ui::Ctx& c, int kind, int slot, float* icon) {
    const int n = std::max(1, radial_menu_slots(kind));
    const float R = 0.36f * std::min(c.w, c.h), r = 0.34f * R, step = 2 * 3.14159265f / n, ring = 0.5f * (R + r);
    const float a = (slot + (kind == RADIAL_MENU_GEAR ? 0.5f : 0.0f)) * step;
    *icon = 0.92f * std::min(2 * ring * std::sin(step * 0.5f), R - r);
    return ImVec2(c.w * 0.5f + std::sin(a) * ring, c.h * 0.5f - std::cos(a) * ring);
}

/// The game's 16:9 picture in the window: its left, its top and its unit (a pixel of its 1280x720)
struct Picture {
    float x, y, u;
};
Picture picture(const ui::Ctx& c, bool hud) {
    Picture p;
    if (c.w * 9 >= c.h * 16) {   // (wider: the height whole, the sides beside it)
        p.u = c.h / 720.0f, p.y = 0;
        // (Ultrawide with its HUD's corner pieces at the screen's edges: the HUD from the window's left)
        p.x = hud && opts.ultrawide && opts.wide_hud ? 0 : (c.w - 1280 * p.u) * 0.5f;
    } else {   // (narrower: the width whole, bars above and below)
        p.u = c.w / 1280.0f, p.x = 0;
        p.y = (c.h - 720 * p.u) * 0.5f;
    }
    return p;
}

/// The D-pad's items around mid: size the icons' size, off their distance from it, u a unit of the 1280x720 picture; glyph:
/// the game's D-pad drawn again under them (a radial menu open: the HUD's own is blurred behind the pause), four white rings,
/// each with its direction's arrow
void draw_radial_dpad_at(ui::Ctx& c, ImVec2 mid, float size, float off, float u, bool glyph) {
    static const float dx[4] = {0, 1, 0, -1}, dy[4] = {-1, 0, 1, 0};
    if (glyph)
        for (int d = 0; d < 4; d++) {
            const ImVec2 q(mid.x + dx[d] * 7.5f * u, mid.y + dy[d] * 7.5f * u);
            c.d->AddCircleFilled(q, 4.6f * u, ui::rgba(40, 40, 40, 235), 24);
            c.d->AddCircle(q, 4.6f * u, ui::rgba(240, 240, 235), 24, 1.6f * u);
            const float a = 2.2f * u, nx = -dy[d], ny = dx[d];
            c.d->AddTriangleFilled(ImVec2(q.x + dx[d] * a, q.y + dy[d] * a),
                                   ImVec2(q.x - dx[d] * a * 0.6f + nx * a, q.y - dy[d] * a * 0.6f + ny * a),
                                   ImVec2(q.x - dx[d] * a * 0.6f - nx * a, q.y - dy[d] * a * 0.6f - ny * a), ui::rgba(240, 240, 235));
        }
    // (a put's flight: from its radial menu slot or its pause menu place to its direction, eased out, shrinking to the
    // D-pad's size; the direction's own icon waits for it to land)
    int fly_dir = -1, fly_kind = 0, fly_slot = -1, fly_layout = 0;
    float fly_x = 0, fly_y = 0, fly_t = 0;
    if (!radial_menu_dpad_fly(&fly_dir, &fly_kind, &fly_slot, &fly_layout, &fly_x, &fly_y, &fly_t) || (fly_slot < 0 && !fly_layout)) fly_dir = -1;
    const bool navi = radial_menu_dpad_mode() == 1;   // (up Navi's: the game's own D-pad right)
    RadialMenuTex tex;
    int count, max;
    for (int d = 0; d < 4; d++) {
        const ImVec2 p(mid.x + dx[d] * off, mid.y + dy[d] * off);
        if (d == 0 && navi) {   // (the HUD's own Navi, as the game's D-pad showed her)
            RadialMenuTex nv{};
            snprintf(nv.file, sizeof nv.file, "UI/Layout2Archive/Common.Product.100.Nin_Ounce_NVN2.bntx.zs");
            snprintf(nv.tex, sizeof nv.tex, "HUDNaviIcon_Body_00");
            if (ImTextureData* t = wheel_icon(nv))
                c.d->AddImage(t->GetTexRef(), ImVec2(p.x - size * 0.5f, p.y - size * 0.5f), ImVec2(p.x + size * 0.5f, p.y + size * 0.5f));
            continue;
        }
        if (!radial_menu_dpad_icon(d, &tex, &count, &max)) continue;
        float sz = size;
        ImVec2 at = p;
        if (d == fly_dir) {
            // (the pause menu's layout: 3840 x 2160 from the middle, y up, fit to the screen, as host/oot_menu.c's mouse)
            const float units = std::max(3840.0f / c.w, 2160.0f / c.h);
            float from_size = size * 1.6f;
            const ImVec2 from = fly_slot >= 0 ? radial_slot_at(c, fly_kind, fly_slot, &from_size)
                                              : ImVec2(c.w * 0.5f + fly_x / units, c.h * 0.5f - fly_y / units);
            const float e = 1 - (1 - fly_t) * (1 - fly_t) * (1 - fly_t);
            at = ImVec2(from.x + (p.x - from.x) * e, from.y + (p.y - from.y) * e), sz = from_size + (size - from_size) * e;
        }
        if (ImTextureData* t = wheel_icon(tex))
            c.d->AddImage(t->GetTexRef(), ImVec2(at.x - sz * 0.5f, at.y - sz * 0.5f), ImVec2(at.x + sz * 0.5f, at.y + sz * 0.5f));
        if (d != fly_dir) wheel_count(c, count, max, ImVec2(p.x + size * 0.5f, p.y + size * 0.5f), size * 0.36f, true);
    }
}
/// page: 0 the HUD's place; the pause menu's Equipment page 1 (over the left of its Link), Items page 2 (the top left of its
/// item's picture) or Collection page 3 (the top right of its item's picture), from the middle as the pause menu is (1280x720:
/// 333,140, 800,145 and 480,127)
void draw_radial_dpad(ui::Ctx& c, bool glyph, int page) {
    const Picture pic = picture(c, page == 0);
    const float u = pic.u, cx = pic.x + 640 * u;
    const ImVec2 mid = page == 1   ? ImVec2(cx - 307 * u, pic.y + 140 * u)
                       : page == 3 ? ImVec2(cx - 160 * u, pic.y + 127 * u)
                       : page == 2 ? ImVec2(cx + 160 * u, pic.y + 145 * u)
                                   : ImVec2(pic.x + 96 * u, pic.y + 164 * u);
    draw_radial_dpad_at(c, mid, 40 * u, 40 * u, u, glyph);
}

// (what radial_overlay_shown found this present, for radial_overlay_draw: the render thread's alone)
int shown_wheel = 0, shown_slot = -1, shown_page = -1;
bool shown_dpad = false;

}   // namespace

bool radial_overlay_shown() {
    shown_slot = -1;
    shown_wheel = radial_menu_open(&shown_slot);
    shown_dpad = !shown_wheel && radial_menu_dpad_hud();
    shown_page = radial_menu_menu_page_now();   // (the pause menu's Equipment 1, Items 2 or Collection 3: the D-pad's items too)
    return shown_wheel || shown_dpad || shown_page > 0;
}

void radial_overlay_draw(ui::Ctx& c) {
    if (shown_wheel) draw_radial_menu(c, shown_wheel, shown_slot);
    // (the D-pad drawn over the HUD's: crisp over the blur of a radial menu)
    if ((shown_dpad || shown_wheel) && radial_menu_dpad_mode()) draw_radial_dpad(c, true, 0);
    else if (shown_page > 0) draw_radial_dpad(c, true, shown_page);
}

}   // namespace mkwvk
