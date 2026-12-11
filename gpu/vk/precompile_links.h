// (Triforce, 12-03) Whether the precompile builds the noted graphics pipelines whole before the title, or leaves them to
// play's links (vk_draw.cpp precompile_run), apart from Vulkan so that tests/test_precompile_links.py runs the rule alone.
//
// The precompile builds every graphics pipeline the play notes name (14,000 to 15,000 on an install that has been played)
// as a whole pipeline, after the preparation has made the stage libraries of their programs. On a start whose caches still
// hold them that is quick; on the start after an update, a new driver or a cleared cache, every one is compiled by the
// driver again: 27 to 35 minutes of an RX 6800 XT's preparation, on top of the libraries, where NVIDIA's driver takes a
// few. Play already has the other way, for every pipeline it meets that no start built: a fast link of the pipeline's
// stage libraries at its first draw (vk_draw.cpp graphics_pipeline, gpl_link), made behind the draws by the program
// read-ahead where the precompile keeps nothing (pipe_warm.h), and the whole build as a job behind it, which replaces the
// link once done (gpl_retire). So the noted pipelines need not be whole before the title: their libraries are (the
// preparation's driver part, warm_fore.h, builds the noted programs' first), and the link is all a first draw needs.
//
// RX_VK_PRECOMPILE_GRAPHICS, read once:
//   whole   every noted graphics pipeline built whole before the title, as before (the default)
//   links   none: each is linked at its first draw (or by the read-ahead before it) and built whole behind the game
// Only where play links at all (the graphics pipeline libraries in use, gpl_wanted): without them a pipeline not built
// before the title is compiled whole at its first draw, and the precompile builds them as before. The compute programs
// and the mesh fallback's are built as before either way. A start that left them does not write the precompile's mark
// that every note is in the caches (RX_VK_LOAD=create's, precompile_covered_write), and its record of what was built
// (built_write) takes no graphics pipeline, so a later start on whole builds them.
// What it costs: the linked pipelines run until their whole builds replace them (the link is not optimised across the
// stages), and those builds take processor time in play. Off by default: a trial for AMD's Windows driver (time to the
// title after an update; GPU time and frame times in the first minutes of play; the pipeline lines).
#pragma once

#include <cstring>

namespace precompile_links {

enum class Mode { Whole, Links };

/// env: RX_VK_PRECOMPILE_GRAPHICS (null when unset). "links" only; anything else is whole, as before
inline Mode mode(const char* env) { return env && !std::strcmp(env, "links") ? Mode::Links : Mode::Whole; }
inline const char* name(Mode m) { return m == Mode::Links ? "links" : "whole"; }

/// Whether the precompile builds the noted graphics pipelines: in whole, and wherever play cannot link (gpl: the graphics
/// pipeline libraries in use)
constexpr bool builds_graphics(Mode m, bool gpl) { return m == Mode::Whole || !gpl; }

}   // namespace precompile_links
