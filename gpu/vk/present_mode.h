/* The swapchain's present mode (vk_main.cpp create_swapchain), as plain code: which of the modes a surface lists is asked
   for, by the Insert menu's VSync row and the two switches. No Vulkan: tests/test_vsync_row.py checks it.

   VSync on, the default, is the choice from before the row. Mailbox where the driver has it: the newest finished frame at
   each refresh of the display, no tearing, and nothing held back (the game paces itself, host/nn_vi.c). Without mailbox,
   immediate on Windows (AMD's driver has no mailbox, and FIFO held anything under 60 fps at 30) and FIFO elsewhere
   (immediate on NVIDIA's X11 path turns vblank off for every output, so other monitors and programs tear).

   VSync off asks for immediate wherever the surface lists it: a frame is on screen the moment it is presented, up to a
   refresh sooner, and torn where that falls inside a refresh. It lifts no limit: the frame rate is the game's own cap
   either way. Where On is immediate already (Windows without mailbox) Off changes nothing, and where the surface lists
   no immediate Off is On.

   RX_VK_FIFO (set) forces FIFO, and RX_VK_IMMEDIATE (set) asks for immediate, over the row, as before it.

   ((Triforce, 12-08) RX_VK_VSYNC_AUTO_FIFO (auto_fifo): VSync On asks for FIFO, as Every refresh. With NVIDIA's driver on
   Linux, mailbox was seen to stall the render thread now and then: a game frame's replay took 3 to 4 times its usual time
   for the same draws, 40-70 ms frames every 1-3 s while moving (an RTX 3060, driver 620.73, KDE Wayland, a 60 Hz TV, the 60
   fps cap: 112 frames of 40 ms or more in 120 s with mailbox, none in 70 s with FIFO, p99 47-53 ms against 18-19 ms). Why
   mailbox stalls there is not known. FIFO holds a frame to the refresh, so this changes when frames are shown: off unless
   set. 1: with NVIDIA's driver on Linux; 2: with any driver (an A/B elsewhere); unset or 0: off, as before) */
#pragma once
#include <cstdlib>

namespace mkwvk::present_mode {

enum Mode { kFifo = 0, kMailbox = 1, kImmediate = 2 };

/// The mode to ask for. mailbox, immediate: the surface lists them (FIFO always is there). vsync: the VSync row.
/// windows: a Windows build. force_fifo, want_immediate: RX_VK_FIFO and RX_VK_IMMEDIATE are set
inline Mode choose(bool mailbox, bool immediate, bool vsync, bool windows, bool force_fifo, bool want_immediate) {
    if (force_fifo) return kFifo;
    const Mode waits = mailbox ? kMailbox : kFifo;
    const bool at_once = want_immediate || !vsync || (windows && waits == kFifo);
    return at_once && immediate ? kImmediate : waits;
}

inline const char* name(int mode) { return mode == kMailbox ? "mailbox" : mode == kImmediate ? "immediate" : "fifo"; }

/// RX_VK_VSYNC_AUTO_FIFO (value, null when unset): VSync On is FIFO. 1 where nvidia_linux (NVIDIA's driver, a Linux build),
/// 2 or more anywhere; unset, 0 or anything else: no
inline bool auto_fifo(const char* value, bool nvidia_linux) {
    const int v = value && *value ? std::atoi(value) : 0;
    return v >= 2 || (v == 1 && nvidia_linux);
}

} // namespace mkwvk::present_mode
