// (Triforce, 12-03) The driver's part of the shader preparation, the noted programs first: which stage libraries are built
// before the title, and the record of the rest (vk_draw.cpp warm_libraries, lib_check_sample, warm_rest_background). Apart
// from Vulkan so that tests/test_warm_fore.py runs it alone.
//
// Why. The driver's part (warm_libraries) builds the two stage libraries of every kept program variant before the title:
// 87,648 to 87,696 libraries of about 42,530 programs in the owner's logs, of which the pipeline notes (what play is known
// to draw: the shipped state list and the player's own) name 9,479, 22%. On NVIDIA that pass is 385 to 451 s cold; on AMD's
// own Windows driver a comment in vk_draw.cpp records about 91,600 libraries in 5,608 s on 16 workers, and the testers' first
// start after an update ran to 1.5 to 2 hours in all. A library the pass did not build costs a draw nothing it does not cost
// today when a library is cold: the draw asks without compiling, is left out until its pipeline is built on a worker, and the
// library is built behind it (gpl_rules.h).
//
// So where it is the rest that takes the hours, the pass before the title builds what the notes name (and the programs a
// state list read in), and records the rest in <prepared>.rest: kept program keys in the pass's own order, with the stamp of
// the part (warmed_stamp_of) and how many of them are built since. Then, as the predicted pipelines are
// (predict_background), the rest is built behind the game on a few idle threads while the frame shown is a light one (the
// title, the menus, a loading screen), and goes on at the next start from where it stopped. The library check of a start
// (lib_check_sample) samples only what the record says is built: the rest is not cold by mistake while it is still to come.
//   RX_VK_WARM_REST=all   every library before the title, as before
//   RX_VK_WARM_REST=idle  the noted programs before the title, the rest behind the game while it is idle
//   RX_VK_WARM_REST=off   the noted programs before the title, the rest left to the draws
// Unset: idle on AMD's drivers but Mesa's RADV (amdvlk and AMD's Windows driver: their compiles are the 1.5 to 2 hours), and
// on any GPU when Compile shaders is Most (compile_level.h: the player chose less before the title); all elsewhere.
// With fewer than kMinNamed programs named (an install whose notes are not made yet) every library is built before the
// title, as before: nothing then says which programs play needs first.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_set>
#include <vector>

namespace warm_fore {

enum class Rest { All, Idle, Off };

inline constexpr size_t kMinNamed = 1000;
inline constexpr uint32_t kMagic = 0x52574654;   // ("TFWR")
inline constexpr uint32_t kVersion = 1;
inline constexpr long kCursorAt = 16;            // (magic, version, the stamp; then the cursor, then the count, then the keys)

/// The rule. env: RX_VK_WARM_REST ("all", "idle" or "off"; anything else as unset); amd_slow: an AMD driver but RADV;
/// most: Compile shaders is Most
inline Rest rest(const char* env, bool amd_slow, bool most) {
    if (env && !strcmp(env, "all")) return Rest::All;
    if (env && !strcmp(env, "idle")) return Rest::Idle;
    if (env && !strcmp(env, "off")) return Rest::Off;
    return amd_slow || most ? Rest::Idle : Rest::All;
}

inline const char* name(Rest r) { return r == Rest::All ? "all" : r == Rest::Idle ? "idle" : "off"; }

/// How many of the program cache's keys (in the pass's order, the noted ones first) are built before the title: the noted
/// ones (named), or every one (all keys)
inline size_t fore(size_t named, size_t keys, Rest r) {
    if (r == Rest::All || named < kMinNamed || named >= keys) return keys;
    return named;
}

/// The record of the rest: what is built of it (cursor) of the keys, for the part's stamp
struct Record {
    uint64_t stamp = 0, cursor = 0;
    std::vector<uint64_t> keys;
    bool done() const { return cursor >= keys.size(); }
};

/// Written whole (.tmp, then put in place). False: not written (the caller says so; the rest is then built before the title)
inline bool record_write(const std::string& path, uint64_t stamp, const std::vector<uint64_t>& keys) {
    const std::string tmp = path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    const uint32_t head[2] = {kMagic, kVersion};
    const uint64_t cursor = 0, n = keys.size();
    bool ok = fwrite(head, 4, 2, f) == 2 && fwrite(&stamp, 8, 1, f) == 1 && fwrite(&cursor, 8, 1, f) == 1 &&
              fwrite(&n, 8, 1, f) == 1 && (keys.empty() || fwrite(keys.data(), 8, keys.size(), f) == keys.size());
    ok = fclose(f) == 0 && ok;
    if (ok) {
        remove(path.c_str());   // (rename does not replace on Windows)
        ok = rename(tmp.c_str(), path.c_str()) == 0;
    }
    if (!ok) remove(tmp.c_str());
    return ok;
}

/// The record at path when it is the stamp's (false: none, another stamp's, or not one)
inline bool record_read(const std::string& path, uint64_t stamp, Record* out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    uint32_t head[2]{};
    Record r;
    uint64_t n = 0;
    bool ok = fread(head, 4, 2, f) == 2 && head[0] == kMagic && head[1] == kVersion && fread(&r.stamp, 8, 1, f) == 1 &&
              r.stamp == stamp && fread(&r.cursor, 8, 1, f) == 1 && fread(&n, 8, 1, f) == 1 && n <= (64u << 20);
    if (ok) {
        r.keys.resize((size_t)n);
        ok = n == 0 || fread(r.keys.data(), 8, (size_t)n, f) == (size_t)n;
    }
    fclose(f);
    if (!ok) return false;
    *out = std::move(r);
    return true;
}

/// How far the rest is built, written over the record's cursor (false: not written)
inline bool cursor_write(const std::string& path, uint64_t cursor) {
    FILE* f = fopen(path.c_str(), "r+b");
    if (!f) return false;
    const bool ok = fseek(f, kCursorAt, SEEK_SET) == 0 && fwrite(&cursor, 8, 1, f) == 1;
    return fclose(f) == 0 && ok;
}

/// The keys a library check leaves out of its sample: the whole rest while any of it is still to build (one built since
/// the last save of the cache that holds it may not be on the disk yet), none once it is all built
inline std::unordered_set<uint64_t> unsampled(const Record& r) {
    std::unordered_set<uint64_t> out;
    if (!r.done()) out.insert(r.keys.begin(), r.keys.end());
    return out;
}

/// The cursor after claim i of the rest was built, with the claims built so far (built[j]: claim j is built): the first
/// claim from the cursor on that is not built yet. Workers end their claims out of order; only a run built whole counts
inline uint64_t cursor_after(const std::vector<bool>& built, uint64_t cursor) {
    while (cursor < built.size() && built[(size_t)cursor]) cursor++;
    return cursor;
}

}   // namespace warm_fore
