// (Triforce) The ray tracing passes' built-in shaders (gpu/vk/shaders/rt_*_spv.h, tests/test_rt_shaders.py): a compiled-in
// array as the two arguments the pipeline helpers take, its words and its size in bytes (VkShaderModuleCreateInfo::codeSize)
#pragma once

#include <cstddef>
#include <cstdint>

namespace mkwvk {
struct BuiltinSpv {
    const uint32_t* code;
    size_t size;   ///< in bytes, as VkShaderModuleCreateInfo::codeSize
};
}   // namespace mkwvk

#define BUILTIN_SPV(words) (::mkwvk::BuiltinSpv{(const uint32_t*)(words), sizeof(words)})
#define BUILTIN_SPV_ARGS(words) (const uint32_t*)(words), sizeof(words)
