/* (hookshot) Two small checks of NVIDIA DLSS's (gpu/vk/vk_dlss.cpp), as plain functions: which scene sizes DLSS can take
   for an output, and a Linux path (UTF-8) for NGX's wide strings. No Vulkan, no NGX: tests/test_dlss_checks.cpp
   checks them. */
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

namespace mkwvk::dlss_checks {

/// Whether a scene of w x h can be DLSS's input for an output of ow x oh: the output 1 to 3 times its size on each axis
/// (DLAA at 1, Ultra Performance at 3: 512x288 for 1536x864, 683x384 for 2048x1152). False while the output is not known
/// (0). The scene's camera and the actor motion take only these, and the upscale draws only these.
inline bool scene_size_fits(uint32_t w, uint32_t h, uint32_t ow, uint32_t oh) {
    return w && h && ow && oh && w <= ow && h <= oh && (uint64_t)w * 3 >= ow && (uint64_t)h * 3 >= oh;
}

/// ((Triforce, 11-22, the performance audit's PRESENT-38, after Source A's) One quality mode's range of render sizes for
/// an output, as NGX answers it (ok: it answered one).
struct ModeRange {
    uint32_t min_w = 0, min_h = 0, max_w = 0, max_h = 0;
    bool ok = false;
};
/// How far outside a range a render size may be and still be that mode's: a 64th of the range's largest size on that
/// axis, 2 pixels at least. The Render resolution row's shares are twelfths of the output rounded up, NGX's own sizes
/// are rounded down: 854x480 against NGX's 853x480 for Ultra Performance at 2560x1440.
constexpr uint32_t mode_slack(uint32_t largest) { return largest / 64 > 2 ? largest / 64 : 2; }
/// The mode (an index into ranges) that takes a render size of w x h for an output of ow x oh, or -1. The first range
/// that holds the size; else, with slack on, the first it is outside of by no more than mode_slack on each axis, and
/// only for a size DLSS scales at all (scene_size_fits: the output 1 to 3 times it). *widened: taken by the slack.
inline int mode_for(const ModeRange* ranges, size_t n, uint32_t w, uint32_t h, uint32_t ow, uint32_t oh, bool slack, bool* widened) {
    *widened = false;
    for (size_t i = 0; i < n; i++) {
        const ModeRange& r = ranges[i];
        if (r.ok && w >= r.min_w && h >= r.min_h && w <= r.max_w && h <= r.max_h) return (int)i;
    }
    if (!slack || !scene_size_fits(w, h, ow, oh)) return -1;
    for (size_t i = 0; i < n; i++) {
        const ModeRange& r = ranges[i];
        if (!r.ok) continue;
        const uint32_t sw = mode_slack(r.max_w), sh = mode_slack(r.max_h);
        if (w + sw >= r.min_w && h + sh >= r.min_h && w <= r.max_w + sw && h <= r.max_h + sh) return *widened = true, (int)i;
    }
    return -1;
}

/// The quality mode a fixed Render resolution asks for (vk_dlss.cpp prepare puts it first among the ranges: Quality's range,
/// half the output up to all of it, holds Balanced's and Performance's sizes too, so the first range that holds a size was
/// Quality's whichever step the player picked). share: vk_menu.h resolution_scale(), in 1/10000 of the output. ModeAny at Auto
/// (0): the game's dynamic size keeps whichever feature holds it. 67 % and every larger step is Quality's
enum ModeWanted : unsigned { ModeAny = 0, ModeQuality, ModeBalanced, ModePerformance, ModeUltraPerformance };
inline ModeWanted mode_wanted(int share) {
    if (share <= 0) return ModeAny;
    if (share < 4000) return ModeUltraPerformance;   // (33 %)
    if (share < 5500) return ModePerformance;        // (50 %)
    if (share < 6200) return ModeBalanced;           // (58 %)
    return ModeQuality;
}

/// ((Triforce, 11-22, the performance audit's PRESENT-32, after Source A's) Whether a feature is made in a one-size mode
/// (NGX's DLAA mode: vk_dlss.cpp prepare's `same` list): its render size is the output's. Before, whenever the two sizes
/// were equal. NVIDIA DLSS with the Render resolution row at Auto starts at the output's size, so it got a one-size
/// feature, and the game's dynamic resolution left that size some frames later: a second feature made in play (Source
/// A's save load-in: 119 ms, then 29.5 ms 17 frames on). With the rule (rule: RX_VK_DLSS_PREWARM=1), one-size only where
/// NVIDIA DLAA is the Upscaler's choice (dlaa); DLSS at the output's size takes the scaled mode whose range holds it
/// (mode_for: Quality's reaches the output's size), and Auto's smaller sizes then draw with that same feature. Off by
/// default: DLSS at full size then draws with the scaled mode's network, not DLAA's, a picture nobody has compared yet
inline bool dlaa_feature(bool rule, bool dlaa, uint32_t rw, uint32_t rh, uint32_t ow, uint32_t oh) {
    const bool full = rw == ow && rh == oh;
    return rule ? full && dlaa : full;
}
/// RX_VK_DLSS_PREWARM (value, null when unset): the rule above is on only when it is 1
inline bool prewarm_rule(const char* text) { return text && *text && std::atoi(text) == 1; }

/// ((Triforce) 12-02) NVPRESENT_ENABLE_SMOOTH_MOTION (value, null when unset): the driver's own frame generation is on when
/// it is set and not 0 (an empty value is not on)
inline bool smooth_motion_on(const char* text) { return text && *text && std::strcmp(text, "0") != 0; }
/// Whether the Frame generation row offers NVIDIA DLSS (gpu/vk/vk_menu.cpp dlssg_offered). Windows: as it was, a build with
/// Streamline's frame generation (streamline_built) that was asked for at this start (asked) or that an NVIDIA RTX card DLSS
/// runs on can take (nvidia_dlss_ok). Linux: only where NGX says DLSS frame generation runs here (ngx_fg), and never with
/// NVIDIA Smooth Motion on: two frame generators would each take the other's frames
inline bool dlssg_offered(bool linux_build, bool streamline_built, bool asked, bool nvidia_dlss_ok, bool ngx_fg, bool smooth_motion) {
    return linux_build ? ngx_fg && !smooth_motion : streamline_built && (asked || nvidia_dlss_ok);
}
/// Whether NVIDIA DLSS is hidden from the row by Smooth Motion alone (Linux, NGX would have it)
inline bool hidden_by_smooth_motion(bool linux_build, bool ngx_fg, bool smooth_motion) { return linux_build && ngx_fg && smooth_motion; }

/// The sentence the Frame generation row's hint gets while Smooth Motion hides NVIDIA DLSS (gpu/vk/vk_menu.cpp hn_framegen_row)
inline constexpr const char* kSmoothMotionNote = " NVIDIA DLSS is not offered while NVIDIA Smooth Motion is on.";
/// Whether the hint carries that sentence. variant < 0 is the text shown now: only while Smooth Motion hides DLSS (hidden). A
/// variant of 0 or more is a text the menu measures its help box by (measure_help takes the tallest of them once per width): on
/// Linux always with the sentence, whatever hidden says now, since NGX's answer may come after the measure was taken
inline bool smooth_motion_note_wanted(bool linux_build, int variant, bool hidden) { return linux_build && (variant >= 0 || hidden); }
/// base and the sentence in out (cap bytes), or base itself when both do not fit: a text is never cut in the middle
inline const char* with_smooth_motion_note(char* out, size_t cap, const char* base) {
    const int n = std::snprintf(out, cap, "%s%s", base, kSmoothMotionNote);
    return n >= 0 && (size_t)n < cap ? out : base;
}
/// Whether to say once (*said: kept by the caller) that Smooth Motion hides NVIDIA DLSS: the first time it does
inline bool say_hidden_once(bool hidden, bool* said) {
    if (!hidden || *said) return false;
    return *said = true;
}

/// Whether s is all ASCII: NGX's Linux library takes only such paths (vk_dlss.cpp wide())
inline bool ascii(std::string_view s) {
    for (const char c : s)
        if ((unsigned char)c >= 0x80) return false;
    return true;
}

/// UTF-8 bytes (a Linux path) as wide characters: UTF-32 where wchar_t has 32 bits (Linux), UTF-16 where it has 16. Decoded
/// here, not through the process's locale. Bytes that are not well-formed UTF-8 (a stray continuation byte, a cut sequence,
/// an overlong form, a surrogate, past U+10FFFF) become U+FFFD, one for each maximal ill-formed part (Unicode's practice);
/// *bad is set when that happened. U+FFFD rather than the raw byte as a character: the raw byte would name another, real
/// path (0xE9 alone would become "é", which NGX writes back as C3 A9), U+FFFD names none.
inline std::wstring utf8_to_wide(std::string_view s, bool* bad = nullptr) {
    std::wstring out;
    out.reserve(s.size());
    const auto put = [&](uint32_t cp) {
        if (sizeof(wchar_t) == 2 && cp > 0xFFFF) {
            cp -= 0x10000;
            out += (wchar_t)(0xD800 + (cp >> 10));
            out += (wchar_t)(0xDC00 + (cp & 0x3FF));
        } else {
            out += (wchar_t)cp;
        }
    };
    const auto replace = [&] {
        put(0xFFFD);
        if (bad) *bad = true;
    };
    size_t i = 0;
    while (i < s.size()) {
        const unsigned char b = (unsigned char)s[i];
        if (b < 0x80) {
            put(b), i++;
            continue;
        }
        // (the lead byte: how many continuation bytes follow, and the first one's range, Unicode's table 3-7)
        int need = 0;
        uint32_t cp = 0;
        unsigned char lo = 0x80, hi = 0xBF;
        if (b >= 0xC2 && b <= 0xDF) {
            need = 1, cp = b & 0x1F;
        } else if (b >= 0xE0 && b <= 0xEF) {
            need = 2, cp = b & 0x0F;
            if (b == 0xE0) lo = 0xA0;   // (no overlongs)
            if (b == 0xED) hi = 0x9F;   // (no surrogates)
        } else if (b >= 0xF0 && b <= 0xF4) {
            need = 3, cp = b & 0x07;
            if (b == 0xF0) lo = 0x90;   // (no overlongs)
            if (b == 0xF4) hi = 0x8F;   // (nothing past U+10FFFF)
        } else {   // (a continuation byte alone, C0, C1, F5 to FF)
            replace(), i++;
            continue;
        }
        size_t j = i + 1;
        int got = 0;
        for (; got < need && j < s.size(); got++, j++) {
            const unsigned char c = (unsigned char)s[j];
            if (c < lo || c > hi) break;
            cp = (cp << 6) | (c & 0x3F);
            lo = 0x80, hi = 0xBF;
        }
        if (got < need) replace();   // (the lead and the good bytes after it: one U+FFFD; the bad byte is read again)
        else put(cp);
        i = j;
    }
    return out;
}

/// ((Triforce, 11-21, the performance audit's PRESENT-37, after Source A's) The preset DLSS draws with while the DLSS model
/// row is stepped through (vk_dlss.cpp prepare). The row goes K, M, L, NVIDIA's default and applies live, so K to L passes
/// M: a feature was made for each preset passed, tens of ms of CPU each, and NGX keeps a released feature's video memory for
/// some seconds: Source A's 16 GB card at 3440x1440 held 1419 MB of DLSS's for K, M and L at once against 813 MB for L
/// alone, and where memory was short NGX refused the next feature. A new preset is taken once the row has held it for
/// `frames`; until then the feature already made draws on with its own. With no feature (the first, or one let go) the
/// row's preset is taken at once
struct PresetSettle {
    unsigned wanted = ~0u;   // (the row's preset, as last seen)
    uint64_t since = 0;      // (the frame it was first seen in)
    /// The preset for frame `now`: want, the row's; have, the feature's; has: there is a feature
    unsigned pick(unsigned want, unsigned have, bool has, uint64_t now, uint64_t frames) {
        if (want != wanted) wanted = want, since = now;
        if (!has || want == have) return want;
        return now - since >= frames ? want : have;
    }
};
/// RX_VK_DLSS_MODEL_SETTLE's frames: 30 when not set; 0 (and what is no number, or less): at once, as before
inline uint64_t settle_frames(const char* text) {
    if (!text || !*text) return 30;
    const long v = std::atol(text);
    return v > 0 ? (uint64_t)v : 0;
}

// ---- ((Triforce) 12-02) DLSS frame generation through NGX on Linux (vk_dlss.cpp dlss_fg_*, vk_framegen.cpp ngx_*) ----

/// The most a card can make, as a multiplier: NGX's NVSDK_NGX_DLSSG_Parameter_MultiFrameCountMax is the made frames per real
/// one (RTX 40: 1, RTX 50: up to 3), so 2x to 4x. No answer (0 or less) is one made frame; never above 4x (no 6x here)
constexpr int ngx_max_multiplier(int count_max) { return (count_max < 1 ? 1 : count_max > 3 ? 3 : count_max) + 1; }
/// The row's DLSS multipliers for a card: 2 up to ngx_max_multiplier, in `out` (3 at most); their count
inline int ngx_multipliers(int count_max, int* out) {
    int n = 0;
    for (int m = 2; m <= ngx_max_multiplier(count_max); m++) out[n++] = m;
    return n;
}
/// The multiplier the card makes for a row choice of `mult` (2 to 4): the choice, held at the card's maximum
constexpr int ngx_row_mult(int mult, int count_max) { return mult > ngx_max_multiplier(count_max) ? ngx_max_multiplier(count_max) : mult; }
/// What takes over when NGX fails to create or evaluate (docs/framegen-resource-failure.md: off for the session, no retry each
/// frame): FSR 3.1 at 2x where it can run, else the renderer's own interpolation at 2x
enum NgxFallback { FALLBACK_FSR3, FALLBACK_OWN };
constexpr int kNgxFallbackMult = 2;
constexpr NgxFallback ngx_fallback(bool fsr3_can_run) { return fsr3_can_run ? FALLBACK_FSR3 : FALLBACK_OWN; }
/// The Frame generation row's multiplier for the frames: opts.framegen (0..8) when the row is not a DLSS choice; while it is
/// (opts.dlssg 1..3 = 2x..4x; the choice zeroes opts.framegen) the card's multiplier, or after a failure the fallback's 2x
/// With NVIDIA Smooth Motion on (the driver makes the frames) a saved DLSS choice is not acted on: the row's own value stays (the
/// zero the choice left, so no second maker; Triforce's own frame generation has no Smooth Motion rule of its own, the
/// notes say to keep it off beside the driver's)
constexpr int effective_framegen(int framegen, int dlssg, int count_max, bool failed, bool smooth_motion) {
    return dlssg < 1 || smooth_motion ? framegen : failed ? kNgxFallbackMult : ngx_row_mult(dlssg + 1, count_max);
}
/// Whether NGX makes the frames now: the row is a DLSS choice, NGX is available, it has not failed, and NVIDIA Smooth Motion is
/// not on (two frame generators would each take the other's frames)
constexpr bool ngx_makes(int framegen, int dlssg, bool available, bool failed, bool smooth_motion) {
    return framegen == 0 && dlssg >= 1 && available && !failed && !smooth_motion;
}

/// A runtime's version, from the file name libnvidia-ngx-dlssg.so.A.B.C
struct RuntimeVersion {
    bool ok = false;
    unsigned a = 0, b = 0, c = 0;
};
inline RuntimeVersion parse_dlssg_runtime(std::string_view name) {
    constexpr std::string_view prefix = "libnvidia-ngx-dlssg.so.";
    RuntimeVersion v;
    if (name.substr(0, prefix.size()) != prefix) return v;
    unsigned part[3] = {0, 0, 0};
    int n = 0;
    bool digits = false;
    for (char ch : name.substr(prefix.size())) {
        if (ch >= '0' && ch <= '9') {
            part[n] = part[n] * 10 + (unsigned)(ch - '0');
            digits = true;
            if (part[n] > 99999) return v;
        } else if (ch == '.' && digits && n < 2) {
            n++, digits = false;
        } else {
            return v;
        }
    }
    if (n != 2 || !digits) return v;
    v.ok = true, v.a = part[0], v.b = part[1], v.c = part[2];
    return v;
}
inline bool newer_runtime(const RuntimeVersion& x, const RuntimeVersion& than) {
    if (!x.ok) return false;
    if (!than.ok) return true;
    return x.a != than.a ? x.a > than.a : x.b != than.b ? x.b > than.b : x.c > than.c;
}
/// "A.B.C" (one static buffer: the log line and the row's text)
inline const char* runtime_text(const RuntimeVersion& v) {
    static char text[24];
    std::snprintf(text, sizeof text, "%u.%u.%u", v.a, v.b, v.c);
    return text;
}

// The HUD over a made frame (shaders/ngx_fg_ui.comp main, overlay): where the learned layer's T is known, B + T * the made
// frame's scene in linear light (the made frame decoded, the sum encoded again); unknown (T < 0): the presented pixel whole
constexpr float kShownMarker = -1.0f;
inline float srgb_decode(float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }
inline float srgb_encode(float v) {
    v = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
    return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
}
/// PQ for y in 0..1 (10000 nits = 1), the ST 2084 constants of the shader
inline float pq_encode_value(float y) {
    const float m1 = 0.1593017578125f, m2 = 78.84375f, c1 = 0.8359375f, c2 = 18.8515625f, c3 = 18.6875f;
    const float p = std::pow(y < 0.0f ? 0.0f : y > 1.0f ? 1.0f : y, m1);
    return std::pow((c1 + c2 * p) / (1.0f + c3 * p), m2);
}
inline float pq_decode_value(float e) {
    const float m1 = 0.1593017578125f, m2 = 78.84375f, c1 = 0.8359375f, c2 = 18.8515625f, c3 = 18.6875f;
    const float p = std::pow(e < 0.0f ? 0.0f : e > 1.0f ? 1.0f : e, 1.0f / m2);
    return std::pow(std::fmax(p - c1, 0.0f) / (c2 - c3 * p), 1.0f / m1);
}
/// HDR off: one channel of the presented frame's pixel, b the HUD's own colour (linear), made the made frame's encoded value
inline float overlay_srgb(float b, float t, float made) { return t < 0.0f ? kShownMarker : srgb_encode(b + t * srgb_decode(made)); }
/// HDR on: the same in the picture's linear light with PQ frames (a white-1 channel: the shader's white and gamma steps cancel)
inline float overlay_pq(float b, float t, float made) { return t < 0.0f ? kShownMarker : pq_encode_value(b + t * pq_decode_value(made)); }

} // namespace mkwvk::dlss_checks
