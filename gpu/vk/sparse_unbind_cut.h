// (Triforce) A sparse buffer's unbinds cut into pieces of at most 8 MiB on Mesa's RADV (vk_memory.cpp sparse_unbind: the
// mirrors' spares, RX_VK_SPARSE_SPARE_MB, are unbound in runs of whole pieces).
//
// RADV over the kernel's GEM_VA2 (SteamOS 3.10's Mesa 26.2.0-devel, a Steam Machine on Navi 33) fills an unbound range of a
// sparse-resident buffer from an 8 MiB buffer of zeroes, in chunks whose mapping is as long as the whole unbind: an unbind
// past 8 MiB overflows that buffer, the kernel refuses it (EINVAL from amdgpu_vm_verify_parameters) and Vulkan reports the
// device lost. RADV also joins the binds of one info that meet (radv_sparse_buffer_bind_memory), unbinds included, so a
// piece of a cut unbind that meets the unbind before it goes in an info of its own. A cut falls on a piece's edge: the whole
// pieces within 8 MiB, or one piece when a piece is larger. Any other driver: the infos as they are.
// Plain functions: tests/test_sparse_unbind_cut.py compiles them with stand-ins for the two Vulkan structures.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace mkwvk::sparse_unbind_cut {

constexpr uint64_t kMost = 8ull << 20;   // (RADV's zeroed buffer)

/// The longest unbind a piece of `unit` bytes allows (a power of two, the largest piece unbound): the whole pieces within 8 MiB,
/// or one piece when it is larger
constexpr uint64_t most(uint64_t unit) {
    const uint64_t u = unit ? unit : 1;
    return std::max<uint64_t>(u, kMost / u * u);
}

/// infos cut for RADV into out (their binds in binds, which the out infos point into; both made anew): each unbind longer
/// than most(unit) in pieces of that, cut at multiples of it from its start, and a new info wherever an unbind would meet the
/// one before it in the same info and the two together pass most(unit). A bind with memory is kept as it is, and keeps its
/// place. Info has buffer, bindCount and pBinds; Bind has resourceOffset, size, memory, memoryOffset and flags
template <class Info, class Bind>
void cut(const std::vector<Info>& infos, uint64_t unit, std::vector<Bind>& binds, std::vector<Info>& out) {
    const uint64_t cap = most(unit);
    size_t n = 0;
    for (const Info& info : infos)
        for (uint32_t i = 0; i < info.bindCount; i++) {
            const Bind& b = info.pBinds[i];
            n += b.memory ? 1 : (size_t)std::max<uint64_t>(1, (b.size + cap - 1) / cap) + 1;
        }
    binds.clear(), out.clear();
    binds.reserve(n);   // (the out infos point into it: it must not move)
    for (const Info& info : infos) {
        size_t first = binds.size();
        uint64_t run = 0;   // (the bytes of the run of unbinds that meet, ending at the last bind of the open info)
        const auto open = [&] {
            if (binds.size() > first) {
                Info o = info;
                o.bindCount = (uint32_t)(binds.size() - first), o.pBinds = binds.data() + first;
                out.push_back(o);
            }
            first = binds.size(), run = 0;
        };
        for (uint32_t i = 0; i < info.bindCount; i++) {
            Bind b = info.pBinds[i];
            if (b.memory) {
                binds.push_back(b), run = 0;
                continue;
            }
            while (b.size) {
                const uint64_t take = std::min(b.size, cap);
                const bool meets = binds.size() > first && !binds.back().memory &&
                                   binds.back().resourceOffset + binds.back().size == b.resourceOffset;
                if (meets && run + take > cap) open();   // (RADV would join them: a new info)
                else if (!meets) run = 0;
                Bind piece = b;
                piece.size = take;
                binds.push_back(piece);
                run += take;
                b.resourceOffset += take, b.size -= take;
            }
        }
        open();
    }
}

}  // namespace mkwvk::sparse_unbind_cut
