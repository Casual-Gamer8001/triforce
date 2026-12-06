// Where the pipelines the draws first need stand in the last sessions' order, against where the draws are (no game, no GPU:
// the rules; vk_draw.cpp order_met, graphics_pipeline, draw_left_out_take). Apart from Vulkan so that tests/test_pipe_ahead.py
// runs them.
//
// (Triforce, 11-22, the performance audit's PIPE-81, after Source B's: its first step.) Where the precompile keeps no
// pipelines (light mode: precompile_keeps_all), every pipeline of a load is new at its first draw: linked there from its
// stage libraries, or by the warm a moment earlier (pipe_warm.h, pipe_order.h). The entry proposes building whole pipelines
// just ahead of the draws on light frames, from the order's next places, and keeping them; and it says to count first:
// each pipeline first drawn, its place ahead of where the draws are (pipe_order.h Front) or none, and whether the warm had
// linked it. Under a third within the window: stop, the builder is not worth its RAM and its compiles.
//
// This is that count, and only it: nothing is built or kept. A line every 600 presents while it grows (with the order used):
// within the window ahead, further ahead, behind, not in the order, and how many of those within the window the warm had
// linked; and whether the builder would be worth it by the entry's rule.
//
// RX_VK_PIPE_AHEAD=<places>: the window, 1024 unset (1 to 4096); 0: not counted.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace pipe_ahead {

inline constexpr int64_t kWindow = 1024;
inline constexpr int64_t kMost = 4096;

/// RX_VK_PIPE_AHEAD: the window in places, kWindow unset; 0 off; clamped to 1..kMost
inline int64_t window(const char* env) {
    if (!env || !*env) return kWindow;
    const long long v = std::atoll(env);
    return v <= 0 ? 0 : v > kMost ? kMost : (int64_t)v;
}

enum class Where { None, Near, Far, Behind };
/// A pipeline first drawn at place in the order (-1: not in it), the draws at front (Front::furthest; -1: not yet placed,
/// counted from the order's start)
inline Where where(int64_t place, int64_t front, int64_t window_places) {
    if (place < 0) return Where::None;
    const int64_t from = front < 0 ? 0 : front;
    if (place < from) return Where::Behind;
    return place - from <= window_places ? Where::Near : Where::Far;
}
/// The entry's rule for the builder: worth it when a third or more of the pipelines first drawn were within the window
inline bool worth(int64_t within, int64_t all) {
    return all > 0 && within * 3 >= all;
}

// ---- (Triforce, 12-05) The builder itself (vk_draw.cpp ahead_main). The count above, in the owner's 12-05 sessions: at the
// save's load 996 of 1000 pipelines first drawn sat within 1024 places ahead, 0 of them linked by the warm. The warm runs on
// the program read-ahead's workers when they read a program, and the read-ahead begins at the first program a draw reads from
// the disk (vk_shader.cpp readahead_ask). With programs loaded before the title (RX_VK_LOAD=start, Triforce's default) and
// every one the draws needed among them, as in his sessions since 12-04 (the first start after an update too: the
// preparation loads them all), no draw read one: the read-ahead never began and nothing was warmed (12-03/12-04, with some
// read from the disk: 214 of 216 linked ahead). The load's first frames linked them on the
// thread replaying: 226 pipelines in the 450-512 ms frame (pipelines 61-66 ms), 451 in the next stall (137 ms of its 252),
// 148 in the one after (45 of 88). So a thread of its own walks the order from where the draws are, at most build_window
// places ahead, and has the warm make each place's pipeline (its note's: the libraries asked of the caches only, the link
// held for the draw by its place, pipe_order.h's bounds). Each place once a session (Walk): the builder's, the read-ahead's
// warm, or a draw that met it first.
//
// RX_VK_PIPE_BUILD_AHEAD=<places>: the builder's window, kWindow unset (1 to kMost); 0: no builder, as before.
/// RX_VK_PIPE_BUILD_AHEAD: the builder's window in places, kWindow unset; 0 off; clamped to 1..kMost
inline int64_t build_window(const char* env) { return window(env); }

/// The order's places and which are done (built, tried, or met by a draw). Not thread-safe: the caller's lock
class Walk {
public:
    explicit Walk(size_t places = 0) : done_(places, 0) {}
    size_t size() const { return done_.size(); }
    /// The next place to build: the nearest not done at or after where the draws are (front; -1: not placed yet, from the
    /// order's start), within window places of it, marked done; -1 when there is none
    int64_t next(int64_t front, int64_t window_places) {
        const int64_t from = front < 0 ? 0 : front;
        const int64_t to = std::min<int64_t>(from + window_places, (int64_t)done_.size() - 1);
        if (cursor_ < from) cursor_ = from;
        while (cursor_ <= to && done_[(size_t)cursor_]) cursor_++;
        if (cursor_ > to) return -1;
        done_[(size_t)cursor_] = 1;
        return cursor_++;
    }
    /// place done by another (the read-ahead's warm, or a draw that met it): true when it was not done before
    bool claim(int64_t place) {
        if (place < 0 || place >= (int64_t)done_.size() || done_[(size_t)place]) return false;
        done_[(size_t)place] = 1;
        return true;
    }
    /// place not made after all (its program not loaded yet): the read-ahead's warm may claim it when it reads the program.
    /// The walk does not come back to it
    void reopen(int64_t place) {
        if (place >= 0 && place < (int64_t)done_.size()) done_[(size_t)place] = 0;
    }
    bool done(int64_t place) const { return place >= 0 && place < (int64_t)done_.size() && done_[(size_t)place]; }

private:
    std::vector<uint8_t> done_;
    int64_t cursor_ = 0;
};

}   // namespace pipe_ahead
