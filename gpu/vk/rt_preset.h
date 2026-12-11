// (Triforce, 12-08) The Graphics tab's Ray tracing row (vk_menu.cpp, opts.rt_preset) and the rows of the Ray tracing settings
// page it sets (opts.rt_*: gpu/vk/vk_rt*.cpp's parts): Off, Low, Medium and High, from the cheapest to the most GPU time, each a
// set of the rows' values. Choosing a preset puts its values in; a row moved by hand makes the preset the one the rows now match,
// else Custom, shown but never picked. The levels are provisional until measured. Pure: tests/test_rt_preset.py
#pragma once

namespace mkwvk::rt_preset {

/// The rows the preset sets, in its values' order: ambient occlusion (0 Off, 1 Low, 2 Medium, 3 High, 4 Ultra), sun shadows, lamp
/// shadows, global illumination, lantern lights, reflections (each 0 off or 1 on), the reflections' max roughness (0 Low,
/// 1 Medium, 2 High, 3 Max)
enum Row { AO, SUN, LAMPS, GI, LANTERNS, REFL, ROUGH, kRows };
/// The preset row's values: OFF to HIGH are presets, CUSTOM the rows matching none (shown, never picked)
enum Preset { OFF, LOW, MEDIUM, HIGH, CUSTOM };
constexpr int kPresets = CUSTOM;
/// The rows with none set: every part off, the roughness at Medium (the Off preset's)
constexpr int kDefaults[kRows] = {0, 0, 0, 0, 0, 0, 1};
/// Each preset's rows (-1: the preset leaves that row as it is). Low: the cheapest parts, the AO at its Low step and the sun's
/// shadows. Medium: the AO at Medium, the bounce light and the reflections (rough ones keep the game's map). High: the AO at High,
/// every part, the reflections on duller surfaces too. The AO's Ultra and the reflections' High and Max are the rows' own, past High
constexpr int kSets[kPresets][kRows] = {
    {0, 0, 0, 0, 0, 0, -1},   // Off
    {1, 1, 0, 0, 0, 0, -1},   // Low
    {2, 1, 0, 1, 0, 1, 0},    // Medium
    {3, 1, 1, 1, 1, 1, 1},    // High
};

/// What preset p makes of the rows v (in place; a value the preset leaves as it is stays). p past the presets: v as it is
inline void apply(int p, int v[kRows]) {
    if (p < 0 || p >= kPresets) return;
    for (int i = 0; i < kRows; i++)
        if (kSets[p][i] >= 0) v[i] = kSets[p][i];
}
/// The preset row's value for the rows v: the first preset they match, else CUSTOM
inline int preset_of(const int v[kRows]) {
    for (int p = 0; p < kPresets; p++) {
        bool same = true;
        for (int i = 0; i < kRows && same; i++) same = kSets[p][i] < 0 || kSets[p][i] == v[i];
        if (same) return p;
    }
    return CUSTOM;
}
/// The preset row's arrow press: from v (Custom included) one step in dir, over the presets alone (Custom is never landed on)
inline int step(int v, int dir) {
    if (v >= kPresets) return dir > 0 ? OFF : HIGH;
    const int n = v + (dir > 0 ? 1 : -1);
    return n < 0 ? HIGH : n >= kPresets ? OFF : n;
}

}   // namespace mkwvk::rt_preset
