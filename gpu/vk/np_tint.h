// ((Triforce) NetPlay's puppets' colours) A texture the host marks is tinted as it is uploaded: a puppet's own copy of a texture
// (host/netplay_chars.c) whose last level's first block is the mark, an ASTC void-extent block of the colour 'NP' 'TI' <id> 1.0
// (the 1 x 1 level, seen from afar alone). Such a texture is made RGBA8 and decoded on the CPU (not kept as BC3, not the GPU's
// decoder: vk_texture.cpp), and its texels after the decode take the entry's colour, keeping their shading (each texel's
// luminance against the texture's mean). Not on a GPU that samples ASTC itself: nothing is decoded there.
// The host names an entry over option_set: HOS_OPT_NP_TINT_BYTE its bytes (r, g, b), then HOS_OPT_NP_TINT_SAID its id.
#pragma once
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
