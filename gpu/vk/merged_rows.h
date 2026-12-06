/* (Triforce, options_version 7; 8 on v0.5.1) The Insert menu's rows that each stand for two saved values (vk_menu.cpp), and
   what an options file from before version 8 becomes (v0.5.1 wrote 7 for its Frame pacing default, with the old rows' keys
   still in it; the 436f9ac-based builds wrote 7 for this, without them: kVersion is 8 so that both are moved, and the second
   has nothing to move). The notes "(Triforce, options_version 7)" across the source and the tests name this change by its
   436f9ac-based number: on this line it is version 8, and version 7 is v0.5.1's Frame pacing default (vk_menu.cpp
   menu_init, "version < 7"); a file of 7 can still have the old rows' keys. The owner: "there's multiple settings that do
   multiple things and they contradict each other ... If a setting can be implemented in some other way, then remove the
   setting entirely". So one row chooses what two did: HDR (and RenoDX HDR), Frame pacing (and Steady frame rate), Low latency
   (NVIDIA Reflex or AMD Anti-Lag 2, by the graphics card's maker). The saved values keep their keys and their meanings, for the
   renderer and the host read them, some before the menu (hdr=, renodx_hdr=,
   frame_pacing=, steady_frame_rate=, nvidia_reflex=, amd_anti-lag_2=): the rows are views of them.
   Frame generation is two rows (the method and the multiplier), below. Plain functions, no Vulkan, no menu: tests/test_merged_rows.py checks them, with a copy of the owner's own options. */
#pragma once

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace mkwvk::merged_rows {

// ---- HDR: Off | Expanded | Native | Native + RenoDX (opts.hdr 0 to 2, opts.renodx 0 or 1: RenoDX runs only with Native) ----
enum { HDR_OFF = 0, HDR_EXPANDED = 1, HDR_NATIVE = 2, HDR_RENODX = 3 };
constexpr int hdr_row(int hdr, int renodx) {
    return hdr == HDR_NATIVE && renodx ? (int)HDR_RENODX : hdr < 0 ? 0 : hdr > HDR_NATIVE ? (int)HDR_NATIVE : hdr;
}
inline void hdr_set(int row, int& hdr, int& renodx) {
    hdr = row >= HDR_RENODX ? (int)HDR_NATIVE : row < 0 ? 0 : row;
    renodx = row >= HDR_RENODX;
}

// ---- Frame pacing: Off | Even (opts.pace 1) | Steady, any rate | Steady, refresh steps (opts.steady_fps 1 and 2, host/pace_steady.h:
// read at the start, a restart). Steady shows frames on an even line too, so it keeps frame_pacing on ----
enum { PACE_OFF = 0, PACE_EVEN = 1, PACE_STEADY_ANY = 2, PACE_STEADY_STEPS = 3 };
constexpr int pacing_row(int pace, int steady) {
    return steady == 1 ? (int)PACE_STEADY_ANY : steady == 2 ? (int)PACE_STEADY_STEPS : pace ? (int)PACE_EVEN : (int)PACE_OFF;
}
inline void pacing_set(int row, int& pace, int& steady) {
    pace = row != PACE_OFF;
    steady = row == PACE_STEADY_ANY ? 1 : row == PACE_STEADY_STEPS ? 2 : 0;
}

// ---- Low latency: Off | On | On + Boost, NVIDIA Reflex on an NVIDIA card (opts.reflex 0 to 2), AMD Anti-Lag 2 on an AMD one
// (opts.antilag 0 or 1: no Boost). No row where neither runs ----
enum Vendor { LATENCY_NONE = 0, LATENCY_NVIDIA = 1, LATENCY_AMD = 2 };
constexpr int latency_hi(Vendor v) { return v == LATENCY_NVIDIA ? 2 : v == LATENCY_AMD ? 1 : 0; }
constexpr int latency_row(Vendor v, int reflex, int antilag) {
    return v == LATENCY_NVIDIA ? (reflex < 0 ? 0 : reflex > 2 ? 2 : reflex) : v == LATENCY_AMD ? (antilag ? 1 : 0) : 0;
}
inline void latency_set(int row, Vendor v, int& reflex, int& antilag) {
    if (v == LATENCY_NVIDIA) reflex = row < 0 ? 0 : row > 2 ? 2 : row;
    else if (v == LATENCY_AMD) antilag = row > 0;
}

// ---- Frame generation as two rows: the method (who makes the frames) and the multiplier (how many). Saved as
// frame_generation_method and frame_generation_multiplier; opts.framegen, opts.fg_by and opts.dlssg stay as run-time values the
// renderer reads, worked out from the two (method_runtime). An older file's three keys become the two once (fg_convert) ----
enum Method { FGM_OFF = 0, FGM_TRIFORCE = 1, FGM_FSR3 = 2, FGM_FSR4 = 3, FGM_DLSS = 4, FGM_LAST = FGM_DLSS };
/// The multiplier: 1 Auto (one made frame per screen refresh, for Triforce and AMD FSR 3.1), 2 to 8 the count
enum { FGX_AUTO = 1, FGX_MAX = 8 };
constexpr int kMethodDefault = FGM_OFF;
constexpr int kMultDefault = FGX_AUTO;
/// NVIDIA DLSS's most where nothing says better (an RTX 50, and Streamline's 4x)
constexpr int kDlssMultMax = 4;
struct FgPick { Method method; int mult; };
constexpr Method fg_method_clamp(int m) { return m < FGM_OFF ? FGM_OFF : m > FGM_LAST ? FGM_LAST : (Method)m; }
constexpr int fg_mult_clamp(int x) { return x < FGX_AUTO ? (int)FGX_AUTO : x > FGX_MAX ? (int)FGX_MAX : x; }
/// An older file's frame_generation (0 Off, 1 Auto, 2 to 8, 9 AMD FSR 4), frame_generation_by (0 the renderer's own, 1 AMD FSR 3.1,
/// -1 missing: the renderer's own) and dlss_frame_generation (1 to 3: NVIDIA DLSS 2x to 4x, over frame_generation, as it ran)
/// as the method and multiplier. RX_VK_FRAMEGEN_MULT's 0 to 9 are frame_generation's values and come here too
constexpr FgPick fg_convert(int framegen, int by, int dlssg) {
    if (dlssg >= 1 && dlssg <= 3) return {FGM_DLSS, dlssg + 1};
    if (framegen <= 0) return {FGM_OFF, (int)FGX_AUTO};
    if (framegen >= 9) return {FGM_FSR4, (int)FGX_AUTO};
    return {by == 1 ? FGM_FSR3 : FGM_TRIFORCE, framegen};
}
/// The method and multiplier a file means: the new keys when it has either (a missing method is Off, a missing multiplier Auto,
/// nothing is converted), else the three old values converted
constexpr FgPick fg_resolve(bool has_method, int method, bool has_mult, int mult, int framegen, int by, int dlssg) {
    if (has_method || has_mult)
        return {has_method ? fg_method_clamp(method) : (Method)kMethodDefault, has_mult ? fg_mult_clamp(mult) : (int)kMultDefault};
    return fg_convert(framegen, by, dlssg);
}
/// The run-time values the renderer reads for a method and multiplier: opts.framegen, opts.fg_by and opts.dlssg as they meant
/// before. NVIDIA DLSS takes 2x to 4x (Auto and 1 are 2x); the others leave dlssg at 0
inline void method_runtime(Method method, int mult, int& framegen, int& by, int& dlssg) {
    const int x = fg_mult_clamp(mult);
    framegen = by = dlssg = 0;
    if (method == FGM_TRIFORCE || method == FGM_FSR3) framegen = x, by = method == FGM_FSR3;
    else if (method == FGM_FSR4) framegen = 9;
    else if (method == FGM_DLSS) dlssg = (x < 2 ? 2 : x > kDlssMultMax ? kDlssMultMax : x) - 1;
}
/// The multiplier a method shows and runs for a saved one: NVIDIA DLSS takes 2x up to dlss_max (Auto is 2x); Triforce and AMD FSR 3.1
/// take it as it is; Off and AMD FSR 4 have none to show, and leave it as it is. Nothing is saved from this: a method change keeps
/// the saved multiplier (only the multiplier row saves one), so Triforce 6x, NVIDIA DLSS (4x), Triforce is 6x again
constexpr int fg_mult_under(Method method, int mult, int dlss_max = kDlssMultMax) {
    const int x = fg_mult_clamp(mult);
    if (method != FGM_DLSS) return x;
    return x < 2 ? 2 : x > dlss_max ? dlss_max : x;
}
/// What the rows show, and what runs, for a saved method and multiplier: AMD FSR 4 where it is not offered is Triforce 2x; NVIDIA
/// DLSS is 2x up to dlss_max. The file keeps what was saved
constexpr FgPick fg_shown(Method method, int mult, bool fsr4_offered, int dlss_max = kDlssMultMax) {
    if (method == FGM_FSR4 && !fsr4_offered) return {FGM_TRIFORCE, 2};
    return {method, fg_mult_under(method, mult, dlss_max)};
}

/// What an options file says of frame generation, read line by line (fg_file_line): the two keys of version 12, and the three
/// older ones (frame_generation, frame_generation_by, dlss_frame_generation) for fg_file_pick
struct FgFile {
    bool has_method = false, has_mult = false;
    int method = 0, mult = 1;
    int framegen = 0, by = -1, dlssg = 0;
};
/// One line of the file: key and its number. Other keys are left alone
inline void fg_file_line(FgFile& f, const char* key, int v) {
    const auto is = [&](const char* name) { return !std::strcmp(key, name); };
    if (is("frame_generation_method")) f.has_method = true, f.method = v;
    else if (is("frame_generation_multiplier")) f.has_mult = true, f.mult = v;
    else if (is("frame_generation")) f.framegen = v;
    else if (is("frame_generation_by")) f.by = v;
    else if (is("dlss_frame_generation")) f.dlssg = v;
}
/// The method and multiplier the file means (fg_resolve)
constexpr FgPick fg_file_pick(const FgFile& f) {
    return fg_resolve(f.has_method, f.method, f.has_mult, f.mult, f.framegen, f.by, f.dlssg);
}

/// A whole options file, line by line, into fg: each "key=number" line goes to fg_file_line. A line is read up to kFgLineMax
/// characters (every key read here fits, with room); what is left of a longer one is dropped, so its tail is never taken for a line
constexpr int kFgLineMax = 256;
inline void fg_file_read(std::FILE* file, FgFile& fg) {
    char line[kFgLineMax];
    bool continued = false;
    while (std::fgets(line, sizeof line, file)) {
        const std::size_t n = std::strlen(line);
        const bool whole = n > 0 && line[n - 1] == '\n';
        const bool skip = continued;
        continued = !whole && n == sizeof line - 1;
        if (skip) continue;
        char* eq = std::strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        fg_file_line(fg, line, std::atoi(eq + 1));
    }
}
/// The frames NVIDIA DLSS makes for each of the game's, as asked at the start: 2 to 4, 0 for none. RX_VK_DLSSG (when set and not
/// empty) is the multiplier itself; otherwise what the file means: the method must be NVIDIA DLSS, and its multiplier is the one
/// the run takes (method_runtime)
inline int fg_dlss_asked(const char* env, const FgFile& fg) {
    int mult;
    if (env && *env) {
        mult = std::atoi(env);
    } else {
        const FgPick pick = fg_file_pick(fg);
        int framegen, by, dlssg;
        method_runtime(pick.method, pick.mult, framegen, by, dlssg);
        mult = dlssg > 0 ? dlssg + 1 : 0;
    }
    return mult >= 2 ? (mult > 4 ? 4 : mult) : 0;
}

/// The next of a row's choices (ascending) from v, dir +1 or -1, wrapping. A value that is not among them (saved where it
/// could run) steps to its neighbours by value
inline int step_in(const int* choices, int n, int v, int dir) {
    if (n <= 0) return v;
    int i = 0;
    while (i < n && choices[i] < v) i++;
    if (i < n && choices[i] == v) return choices[(i + (dir > 0 ? 1 : n - 1)) % n];
    return dir > 0 ? choices[i % n] : choices[(i + n - 1) % n];
}

// ---- The options file from before version 8 ----
constexpr int kVersion = 8;            // (vk_menu.cpp save writes it)
constexpr int kHandheldOutput = 7;     // (the Output resolution row's 1536x864, the game's handheld profile: opts.output_res 7)
/// The keys a file before version 8 can have that the menu no longer writes, each row's job done otherwise: quality_preset (its
/// memory limits are the card's own, sized from its video memory), upscaling (the window's filter follows the sizes:
/// upscaler_rows.h auto_filter), reflex_frame_limit (off, its old default, until it has been played: RX_VK_REFLEX_LIMIT=1
/// for a run, vk_menu.h reflex_limit), handheld_profile (an Output
/// resolution), stick_dead_zone (each stick's own row). Version 12 adds frame_generation, frame_generation_by and
/// dlss_frame_generation (the method and multiplier rows keep what they meant: FgFile, read once by menu_init). save drops their lines
constexpr const char* kDropped[] = {"quality_preset", "upscaling", "reflex_frame_limit", "handheld_profile", "stick_dead_zone",
                                    "frame_generation", "frame_generation_by", "dlss_frame_generation"};
constexpr int kDroppedCount = sizeof kDropped / sizeof kDropped[0];
/// What a file before version 8 had in those keys that 8 keeps elsewhere (the struct keeps its first name)
struct Before7 {
    int handheld = 0;       // (handheld_profile=)
    int stick_shared = 0;   // (stick_dead_zone=: 0 XInput's ~24%, 1 to 5 the shares below)
};
/// The stick dead zone row's shares, in percent (host/nn_hid.c hos_stick_axis's cuts: a stick's own of the same percent cuts
/// at the same place, hos_stick_axis_own); -1 XInput's own, the Left and Right stick dead zones' Default
constexpr int kSharedZone[6] = {-1, 5, 10, 15, 20, 30};
/// A file from before version 8 as 8 has it, the same in play: the handheld profile as the Output resolution's handheld
/// size, the shared stick dead zone in each stick's own row where it had none of its own
inline void migrate(int version, const Before7& old, int& output_res, int& lstick_dead_zone, int& rstick_dead_zone) {
    if (version >= kVersion) return;
    if (old.handheld) output_res = kHandheldOutput;
    const int shared = old.stick_shared > 0 && old.stick_shared < 6 ? kSharedZone[old.stick_shared] : -1;
    if (lstick_dead_zone < 0) lstick_dead_zone = shared;
    if (rstick_dead_zone < 0) rstick_dead_zone = shared;
}

// ---- what the Frame generation rows ask of the menu: a restart, and a sentence on the HDR pause ----
/// The value the restart rule compares, from the method and multiplier chosen: on Windows the DLSS state (0 when the method is not
/// DLSS, else its multiplier as DLSS takes it, Auto being 2x), anywhere else 0. The menu asks when it opens and when it closes, and
/// a restart is wanted only when the two differ: changing and changing back asks nothing, and no other method asks
constexpr int fg_restart_value(bool windows, Method method, int mult) {
    if (!windows || method != FGM_DLSS) return 0;
    return mult < 2 ? 2 : mult > kDlssMultMax ? kDlssMultMax : mult;
}
/// One of the two rows' value for the restart rule, so that the prompt names the row that changed. The decision is the combined
/// value's (fg_restart_value: a restart is wanted while it differs from the start's, `start`); the names: switching NVIDIA DLSS on
/// or off is the method row's, changing its multiplier alone (DLSS before and after) the multiplier row's. Without a start yet
/// (have_start false) it is the combined value
constexpr int fg_restart_row_value(bool windows, bool mult_row, Method method, int mult, bool have_start, int start) {
    const int now = fg_restart_value(windows, method, mult);
    if (!have_start) return now;
    const bool dlss_switched = (now != 0) != (start != 0);
    return mult_row == dlss_switched ? start : now;
}
/// What the method's help says of the HDR pause, from the run's conditions: HDR Native on an HDR screen (native), and RenoDX's
/// RGBA16F scene (renodx, decided at the start). HDRNOTE_PAUSED: the renderer's own makes the frames now, and HDR Expanded keeps the
/// method. HDRNOTE_RESTART: the same, but it comes back only after a restart. NVIDIA DLSS has no sentence here: on Windows it is
/// not paused, and where it is held on Linux the text is yet to be written (see the DLSS line, hn_fg_dlss)
enum HdrNote { HDRNOTE_NONE, HDRNOTE_PAUSED, HDRNOTE_RESTART };
constexpr HdrNote fg_hdr_note(Method method, bool native, bool renodx) {
    if (method == FGM_FSR3) return native ? HDRNOTE_PAUSED : HDRNOTE_NONE;
    if (method == FGM_FSR4) return renodx ? HDRNOTE_RESTART : native ? HDRNOTE_PAUSED : HDRNOTE_NONE;
    return HDRNOTE_NONE;
}

} // namespace mkwvk::merged_rows
