// (Triforce, 12-03) The preparation's translation pass without the driver's shader modules (vk_draw.cpp prepare_run,
// vk_shader.cpp seed_program and make_module), apart from Vulkan so that tests/test_prepare_modules.py can run its rule.
//
// A first start and a start after an update translate every graphics program of the game's shader list (tens of thousands,
// each for up to three vertex input variants: prepare_run) into the program cache (triforce_programs.bin). Translating a
// program ended in make_module for each of its stages: the module's checksum, RenoDX's replacement, the water's simplified
// filter, the fog's froxels and the NaN selects' rewrites (each a pass over the SPIR-V), then the driver's vkCreateShaderModule
// and the notes kept by module. prepare_run then destroyed every one of them at once: what the pass keeps is the translation
// alone (program_cache_save writes the stages' SPIR-V as translated, their bindings and their info; nothing a module's making
// gives). The stage libraries (warm_libraries) and play read the programs back from the cache and make their modules there,
// inside the same fault guard (vk_draw.cpp extern_guarded_shader_module), so a driver that faults making one still leaves that
// program out, at that point instead.
//
// So in that pass a graphics program's stages are translated and saved with no module made: make_module returns none at once
// on a thread translating for the pass, and the translation's check that every stage has its module stands aside there. Not
// for the compute programs, whose texture variants the pass builds into compute pipelines (seed_compute), nor anywhere else a
// program is translated (play, the state list's precompile). What it saves is processor time in the pass, on every card: the
// rewrites' passes over each module everywhere, and whatever the driver does to a module it is handed (its own parse of the
// SPIR-V, at least). RX_VK_PREPARE_MODULES=1: made and destroyed as before.
#pragma once

#include <cstring>

namespace mkwvk::prepare_modules {

/// RX_VK_PREPARE_MODULES: "1" the pass's graphics programs' modules made and destroyed as before; unset, empty or any other
/// value: none made
inline bool made(const char* env) {
    return env && std::strcmp(env, "1") == 0;
}

/// Whether make_module hands this module to the driver. pass_graphics: the thread translates a graphics program for the
/// preparation's pass (vk_draw.cpp prepare_run's workers); made: the switch above
inline bool make(bool pass_graphics, bool made) {
    return !pass_graphics || made;
}

} // namespace mkwvk::prepare_modules
