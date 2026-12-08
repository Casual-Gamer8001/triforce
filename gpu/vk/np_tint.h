// ((Triforce) NetPlay's puppets' colours) A texture the host marks is tinted as it is uploaded: a puppet's own copy of a texture
// (host/netplay_chars.c) whose last level's first block is the mark, an ASTC void-extent block of the colour 'NP' 'TI' <id> 1.0
// (the 1 x 1 level, seen from afar alone). Such a texture is made RGBA8 and decoded on the CPU (not kept as BC3, not the GPU's
// decoder: vk_texture.cpp), and its texels after the decode are dyed by the entry's parts (apply). Not on a GPU that samples ASTC itself: nothing is decoded there.
// A BC1 or BC3 texture is marked in its last level's first colour block (id_of_bc), a BC7 one in its first block (id_of_bc7): it
// is made RGBA8, its blocks decoded on the CPU (decode_bc) and tinted the same.
// The host names an entry over option_set: HOS_OPT_NP_TINT_BYTE its bytes (its parts: each one's colour, band and areas: parse),
// then HOS_OPT_NP_TINT_SAID its id. The dye is the launcher's (launcher TextureRecolor.cs Weight and Dye), so a puppet looks as
// its player's own Link does.
#pragma once
#include <algorithm>
#include <atomic>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "vk_bc_decoder.h"   // (BC7: Skyline's decoder, as the Salesman's)

namespace np_tint {

struct Part {
    float lin[3];                   // (its colour, linear)
    float hue_lo, hue_hi, min_sat, min_val, max_val;
    int nrects = 0;
    float rects[4][4];
    float ym = 0.1f;                // (the band's median luminance, from level 0)
};
struct Entry { std::vector<Part> parts; bool measured = false; };
constexpr size_t kBytes = 512;   // (host/netplay_chars.c NP_TINT_BYTES)
constexpr uint32_t kPartMin = 1000;   // (a mark from here up: a character's part texture, drawn as it is; a puppet's draws dye a copy)
constexpr uint32_t kPalette = 0x40000000u;   // (an id with this bit: a puppet's skinning palette's place, its slot in the low byte)
constexpr int kSlots = 32, kPalettes = 8;   // (a model's parts' palettes, two each)
inline uint64_t palettes[kSlots][kPalettes];   // (each puppet's last palettes seen: they take turns a frame, and the renderer runs
inline int palette_at[kSlots];                 //  frames behind the game)
inline std::atomic<int> palettes_any{0};
inline std::mutex mu;
inline std::string in;
inline std::unordered_map<uint32_t, Entry> entries;

inline float to_lin(int v) {
    static const auto table = [] {
        std::array<float, 256> t{};
        for (int i = 0; i < 256; i++) { const float x = i / 255.0f; t[i] = x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f); }
        return t;
    }();
    return table[v];
}
inline uint8_t to_srgb(float x) {
    x = std::clamp(x, 0.0f, 1.0f);
    const float s = x <= 0.0031308f ? x * 12.92f : 1.055f * std::pow(x, 1 / 2.4f) - 0.055f;
    return (uint8_t)std::clamp((int)(s * 255 + 0.5f), 0, 255);
}

/// the host's bytes for a tint (host/netplay_chars.c tint_say): u8 parts, each r g b, u16 hues x 10, u8 saturation and values x 250,
/// u8 areas, each four u16 x 10000
inline bool parse(const std::string& b, Entry& e) {
    size_t k = 1;
    auto u8 = [&](float d) { return k < b.size() ? (uint8_t)b[k++] / d : 0.0f; };
    auto u16 = [&](float d) { if (k + 2 > b.size()) return 0.0f; const unsigned v = (uint8_t)b[k] | (uint8_t)b[k + 1] << 8; k += 2; return v / d; };
    const int n = b.empty() ? 0 : (uint8_t)b[0];
    for (int i = 0; i < n; i++) {
        if (k + 11 > b.size()) return false;
        Part p;
        for (int c = 0; c < 3; c++) p.lin[c] = to_lin((uint8_t)b[k++]);
        p.hue_lo = u16(10), p.hue_hi = u16(10), p.min_sat = u8(250), p.min_val = u8(250), p.max_val = u8(250);
        p.nrects = std::min(4, (int)u8(1));
        for (int r = 0; r < p.nrects; r++)
            for (int x = 0; x < 4; x++) p.rects[r][x] = u16(10000);
        if (k > b.size()) return false;
        e.parts.push_back(p);
    }
    return true;
}

inline void option(int id, int value, int byte_id, int said_id) {
    std::lock_guard lk(mu);
    if (id == byte_id) {
        if (in.size() < kBytes) in += (char)(value & 0xff);
    } else if (id == said_id && ((uint32_t)value & kPalette)) {   // (a puppet's palette: its place's 8 bytes; 0 its puppet gone)
        const int slot = value & 0xff;
        if (slot < kSlots && in.size() >= 8) {
            uint64_t a = 0;
            for (int i = 0; i < 8; i++) a |= (uint64_t)(uint8_t)in[i] << (8 * i);
            bool seen = false;
            for (int i = 0; i < kPalettes; i++) seen |= palettes[slot][i] == a;
            if (!a) std::memset(palettes[slot], 0, sizeof palettes[slot]);
            else if (!seen) {   // (a place another puppet had before is this one's now)
                for (int k = 0; k < kSlots; k++)
                    for (int i = 0; k != slot && i < kPalettes; i++)
                        if (palettes[k][i] == a) palettes[k][i] = 0;
                palettes[slot][palette_at[slot]++ % kPalettes] = a;
            }
            int any = 0;
            for (int k = 0; k < kSlots; k++)
                for (int i = 0; i < kPalettes; i++) any |= palettes[k][i] != 0;
            palettes_any.store(any, std::memory_order_relaxed);
        }
        in.clear();
    } else if (id == said_id) {
        Entry e;
        if (parse(in, e) && !e.parts.empty()) entries[(uint32_t)value] = std::move(e);
        in.clear();
    }
}

/// the id a texture's last level's first block marks, 0 none
inline uint32_t id_of(const uint8_t b[16]) {
    static const uint8_t head[8] = {0xfc, 0xfd, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    if (std::memcmp(b, head, 8) || b[8] != 0x4e || b[9] != 0x50 || b[10] != 0x49 || b[11] != 0x54) return 0;
    return (uint32_t)(b[12] | b[13] << 8);
}

/// the id a BC1 block (or BC3's colour half) marks: colours 'NP' and 'TI' (4 colours: the first the greater), then the id and A5 5A
inline uint32_t id_of_bc(const uint8_t b[8]) {
    if (b[0] != 0x50 || b[1] != 0x4e || b[2] != 0x54 || b[3] != 0x49 || b[6] != 0xa5 || b[7] != 0x5a) return 0;
    return (uint32_t)(b[4] | b[5] << 8);
}

/// the id a BC7 block marks: a first byte of 0 (BC7's reserved mode, no texture's block), 'N' 'P' 'T' 'I', the id, A5 5A
inline uint32_t id_of_bc7(const uint8_t b[16]) {
    if (b[0] != 0 || b[1] != 0x4e || b[2] != 0x50 || b[3] != 0x54 || b[4] != 0x49 || b[7] != 0xa5 || b[8] != 0x5a) return 0;
    return (uint32_t)(b[5] | b[6] << 8);
}

/// BC1 (kind 1), BC3 (3) or BC7 (7) blocks, tw x th of them in rows, decoded into w x h RGBA8 texels
inline void decode_bc(int kind, const uint8_t* blocks, uint32_t tw, uint32_t th, uint8_t* out, uint32_t w, uint32_t h) {
    if (kind == 7) {
        for (uint32_t by = 0; by < th; by++)
            for (uint32_t bx = 0; bx < tw; bx++)
                bcn::DecodeBc7(blocks + ((size_t)by * tw + bx) * 16, out + ((size_t)by * 4 * w + bx * 4) * 4, bx * 4, by * 4, w, h);
        return;
    }
    const uint32_t bpb = kind == 3 ? 16 : 8;
    for (uint32_t by = 0; by < th; by++)
        for (uint32_t bx = 0; bx < tw; bx++) {
            const uint8_t* b = blocks + ((size_t)by * tw + bx) * bpb;
            uint8_t alpha[16];
            if (kind == 3) {   // (the alpha half: two ends and 3-bit indices)
                uint8_t a[8] = {b[0], b[1]};
                if (a[0] > a[1]) for (int i = 1; i < 7; i++) a[i + 1] = (uint8_t)(((7 - i) * a[0] + i * a[1]) / 7);
                else {
                    for (int i = 1; i < 5; i++) a[i + 1] = (uint8_t)(((5 - i) * a[0] + i * a[1]) / 5);
                    a[6] = 0, a[7] = 255;
                }
                uint64_t bits = 0;
                for (int i = 0; i < 6; i++) bits |= (uint64_t)b[2 + i] << (8 * i);
                for (int i = 0; i < 16; i++) alpha[i] = a[bits >> (3 * i) & 7];
                b += 8;
            }
            const uint16_t c0 = (uint16_t)(b[0] | b[1] << 8), c1 = (uint16_t)(b[2] | b[3] << 8);
            uint8_t c[4][4];
            auto rgb = [](uint16_t v, uint8_t* o) {
                o[0] = (uint8_t)((v >> 11 & 31) * 255 / 31), o[1] = (uint8_t)((v >> 5 & 63) * 255 / 63), o[2] = (uint8_t)((v & 31) * 255 / 31), o[3] = 255;
            };
            rgb(c0, c[0]), rgb(c1, c[1]);
            for (int k = 0; k < 3; k++) {
                if (c0 > c1 || kind == 3) c[2][k] = (uint8_t)((2 * c[0][k] + c[1][k]) / 3), c[3][k] = (uint8_t)((c[0][k] + 2 * c[1][k]) / 3);
                else c[2][k] = (uint8_t)((c[0][k] + c[1][k]) / 2), c[3][k] = 0;
            }
            c[2][3] = 255, c[3][3] = c0 > c1 || kind == 3 ? 255 : 0;
            const uint32_t idx = (uint32_t)(b[4] | b[5] << 8 | b[6] << 16 | (uint32_t)b[7] << 24);
            for (int i = 0; i < 16; i++) {
                const uint32_t x = bx * 4 + (i & 3), y = by * 4 + (i >> 2);
                if (x >= w || y >= h) continue;
                uint8_t* p = out + ((size_t)y * w + x) * 4;
                std::memcpy(p, c[idx >> (2 * i) & 3], 4);
                if (kind == 3) p[3] = alpha[i];
            }
        }
}

/// the puppet whose skinning palette a draw reads (its vertex stage's uniform buffers a and b, their sizes), -1 none. The game keeps
/// two palettes an instance, side by side, and draws from each in turn: the one told, or its neighbour (its size, to 256 bytes)
inline int puppet_of(uint64_t a, uint32_t sa, uint64_t b, uint32_t sb) {
    if (!palettes_any.load(std::memory_order_relaxed) || (!a && !b)) return -1;
    const uint64_t na = ((uint64_t)sa + 255) & ~255ull, nb = ((uint64_t)sb + 255) & ~255ull;
    std::lock_guard lk(mu);
    for (int k = 0; k < kSlots; k++)   // (its own first: two puppets' palettes can lie side by side)
        for (int i = 0; i < kPalettes; i++)
            if (const uint64_t p = palettes[k][i]; p && ((a && a == p) || (b && b == p))) return k;
    for (int k = 0; k < kSlots; k++)
        for (int i = 0; i < kPalettes; i++) {
            const uint64_t p = palettes[k][i];
            if (p && ((a && na && (a == p + na || a + na == p)) || (b && nb && (b == p + nb || b + nb == p)))) return k;
        }
    return -1;
}
/// a puppet's dye of a part texture: its entry's id (the slot in the high half), 0 none
inline uint32_t entry_for(int slot, uint32_t part) {
    if (slot < 0 || part < kPartMin) return 0;
    const uint32_t id = (uint32_t)slot << 16 | part;
    std::lock_guard lk(mu);
    return entries.count(id) ? id : 0;
}

/// how much a texel (RGBA8 at p, place x, y of w x h) belongs to a part's band, 0-1 (launcher TextureRecolor.Weight)
inline float weight(const Part& b, const uint8_t* p, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    if (b.nrects) {
        const float u = (x + 0.5f) / w, v = (y + 0.5f) / h;
        bool in_rect = false;
        for (int r = 0; r < b.nrects && !in_rect; r++)
            in_rect = u >= b.rects[r][0] && u < b.rects[r][2] && v >= b.rects[r][1] && v < b.rects[r][3];
        if (!in_rect) return 0;
    }
    if (b.hue_lo == 0 && b.hue_hi >= 360 && b.min_sat <= 0 && b.min_val <= 0) return 1;
    const float r = p[0] / 255.0f, g = p[1] / 255.0f, bl = p[2] / 255.0f;
    const float mx = std::max(r, std::max(g, bl)), mn = std::min(r, std::min(g, bl)), d = mx - mn;
    if (mx <= 0) return 0;
    const float s = d / mx;
    const float hue = d <= 0 ? 0 : mx == r ? 60 * std::fmod((g - bl) / d + 6, 6.0f) : mx == g ? 60 * ((bl - r) / d + 2) : 60 * ((r - g) / d + 4);
    float inside;
    if (b.hue_hi - b.hue_lo >= 360) inside = 1;
    else {
        const float span = std::fmod(b.hue_hi - b.hue_lo + 360, 360.0f), off = std::fmod(hue - b.hue_lo + 360, 360.0f);
        const float dist = off <= span ? 0 : std::min(off - span, 360 - off);
        inside = std::clamp(1 - dist / 10.0f, 0.0f, 1.0f);
    }
    const float sat = b.min_sat <= 0 ? 1 : std::clamp((s - b.min_sat) / 0.06f + 0.5f, 0.0f, 1.0f);
    const float val = std::clamp((mx - b.min_val) / 0.04f + 0.5f, 0.0f, 1.0f) * std::clamp((b.max_val - mx) / 0.04f + 0.5f, 0.0f, 1.0f);
    return inside * sat * val;
}
inline float lum(const uint8_t* p) { return 0.2126f * to_lin(p[0]) + 0.7152f * to_lin(p[1]) + 0.0722f * to_lin(p[2]); }

/// a texture's texels (RGBA8, w x h, one level) dyed as the launcher dyes them (TextureRecolor.Dye): each part's texels keep
/// their luminance against the band's median (measured on level 0, or the first level seen), carried onto its colour
inline void apply(uint32_t id, uint8_t* px, uint32_t w, uint32_t h, bool level0) {
    Entry e;
    {
        std::lock_guard lk(mu);
        auto it = entries.find(id);
        if (it == entries.end()) return;
        if (level0 || !it->second.measured) {
            for (Part& p : it->second.parts) {
                std::vector<float> ys;
                for (uint32_t y = 0; y < h; y++)
                    for (uint32_t x = 0; x < w; x++) {
                        const uint8_t* t = px + ((size_t)y * w + x) * 4;
                        if (weight(p, t, x, y, w, h) > 0.5f) ys.push_back(lum(t));
                    }
                if (!ys.empty()) std::nth_element(ys.begin(), ys.begin() + ys.size() / 2, ys.end());
                p.ym = ys.empty() ? 0.1f : std::max(ys[ys.size() / 2], 1e-4f);
            }
            it->second.measured = true;
        }
        e = it->second;
    }
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++) {
            uint8_t* t = px + ((size_t)y * w + x) * 4;
            for (const Part& p : e.parts) {
                const float wt = weight(p, t, x, y, w, h);
                if (wt <= 0) continue;
                const float ty = std::max(0.2126f * p.lin[0] + 0.7152f * p.lin[1] + 0.0722f * p.lin[2], 1e-4f);
                const float q = p.ym * std::pow(ty / p.ym, 0.62f), k = q / ty * (lum(t) / p.ym);
                for (int c = 0; c < 3; c++) {
                    const float o = to_lin(t[c]);
                    t[c] = to_srgb(o + (p.lin[c] * k - o) * wt);
                }
                break;
            }
        }
}

}  // namespace np_tint
