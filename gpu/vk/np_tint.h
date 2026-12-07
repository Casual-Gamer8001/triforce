// ((Triforce) NetPlay's puppets' colours) A texture the host marks is tinted as it is uploaded: a puppet's own copy of a texture
// (host/netplay_chars.c) whose last level's first block is the mark, an ASTC void-extent block of the colour 'NP' 'TI' <id> 1.0
// (the 1 x 1 level, seen from afar alone). Such a texture is made RGBA8 and decoded on the CPU (not kept as BC3, not the GPU's
// decoder: vk_texture.cpp), and its texels after the decode take the entry's colour, keeping their shading (each texel's
// luminance against the texture's mean). Not on a GPU that samples ASTC itself: nothing is decoded there.
// A BC1 or BC3 texture is marked in its last level's first colour block (id_of_bc): it is made RGBA8, its blocks decoded on the CPU
// (decode_bc) and tinted the same.
// The host names an entry over option_set: HOS_OPT_NP_TINT_BYTE its bytes (r, g, b), then HOS_OPT_NP_TINT_SAID its id.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

namespace np_tint {

struct Entry { uint8_t rgb[3]; };
inline std::mutex mu;
inline std::string in;
inline std::unordered_map<uint32_t, Entry> entries;

inline void option(int id, int value, int byte_id, int said_id) {
    std::lock_guard lk(mu);
    if (id == byte_id) {
        if (in.size() < 256) in += (char)(value & 0xff);
    } else if (id == said_id) {
        if (in.size() >= 3) entries[(uint32_t)value] = Entry{{(uint8_t)in[0], (uint8_t)in[1], (uint8_t)in[2]}};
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

/// BC1 (kind 1) or BC3 (3) blocks, tw x th of them in rows, decoded into w x h RGBA8 texels
inline void decode_bc(int kind, const uint8_t* blocks, uint32_t tw, uint32_t th, uint8_t* out, uint32_t w, uint32_t h) {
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

inline bool entry(uint32_t id, Entry* out) {
    std::lock_guard lk(mu);
    auto it = entries.find(id);
    if (it == entries.end()) return false;
    *out = it->second;
    return true;
}

/// texels (RGBA8, n of them) tinted toward the colour: each keeps its luminance's ratio to the mean
inline void apply(const Entry& e, uint8_t* px, size_t n) {
    double sum = 0;
    size_t k = 0;
    for (size_t i = 0; i < n; i++)
        if (px[4 * i + 3]) sum += 0.2126 * px[4 * i] + 0.7152 * px[4 * i + 1] + 0.0722 * px[4 * i + 2], k++;
    const double mean = k ? std::max(sum / (double)k, 1.0) : 128.0;
    for (size_t i = 0; i < n; i++) {
        uint8_t* p = px + 4 * i;
        const double y = 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2], s = y / mean;
        for (int c = 0; c < 3; c++) p[c] = (uint8_t)std::lround(std::clamp(e.rgb[c] * s, 0.0, 255.0));
    }
}

}  // namespace np_tint
