// (Triforce, 11-23) The GPU's busy time as the union of the recordings' timestamp intervals, for the game's dynamic resolution's
// clock (vk_replay.cpp ts_dyn_present). The clock summed each recording's interval, top of the pipe to its end. On AMD's
// Windows driver a recording's first timestamp is written when the command processor reaches it, while the recording before
// it still runs, so the intervals of a frame's 20 to 30 recordings overlap and their sum counts the overlaps again: on an RX
// 6700 XT at 2560 x 1440 the sum came to 14.9 ms where the replay's whole span was 7.8 ms (scale 1.9), and Resolution Auto
// drew the 3D at 854 x 480 with the card half idle. The union counts each moment once.
//
// Intervals come in the order their recordings are read back, which on one queue is the order they ran; one that begins
// before the last one's end adds only what lies past that end. One read back out of order (it began before an interval
// already counted) adds only its part past the latest end: the busy time is then under, never over, the truth.
// tests/test_gpu_busy.py
#pragma once

#include <cstdint>

namespace mkwvk::gpu_busy {

struct Union {
    uint64_t end = 0;     // (the latest end counted, in timestamp ticks)
    uint64_t ticks = 0;   // (the busy ticks counted so far)

    /// A recording's interval [begin, finish), in the queue's timestamp ticks
    void add(uint64_t begin, uint64_t finish) {
        if (finish <= begin) return;
        if (begin >= end) {
            ticks += finish - begin;
            end = finish;
        } else if (finish > end) {
            ticks += finish - end;
            end = finish;
        }
    }
};

// (Triforce, 12-03) The GPU's time a frame for the settings that read it every 120 presents (vk_replay.cpp log_frame_stats:
// Auto (this PC)'s tuning and the movie networks' cut), in ms. They read the recordings' intervals summed, which on AMD's
// driver came to about 1.9 times the card's busy time: on a card half idle the tuning stepped the Grass distance, the Shadow
// resolution and then the Render resolution down where frames were missed for the processor's sake, and never found the
// processor the limit. Now the clock's rule: the union of the intervals, and while the card is not the frame's limit (the host
// does not wait for it: ts_gpu_limited) at most the replay's span between the frame's timestamp reports (when the game writes
// them: span_ms > 0), for a recording that waits on the GPU for an event the CPU sets later counts that wait in the union too.
// union_on false (RX_VK_DYNRES_UNION=0): the sum, as before. Where recordings do not overlap (NVIDIA's driver) the union is the sum
inline double frame_ms(double sum_ms, double union_ms, bool union_on, bool gpu_limited, double span_ms) {
    if (!union_on) return sum_ms;
    if (!gpu_limited && span_ms > 0 && union_ms > span_ms) return span_ms;
    return union_ms;
}

}  // namespace mkwvk::gpu_busy
