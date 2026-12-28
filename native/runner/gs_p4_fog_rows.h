#pragma once

#include "gs_cpu_fastpath.h"

namespace drakengard {

// Called only after the row dispatch has proved disjoint color/depth writes,
// bounded perspective inputs and no overlap between sampled and written pages.
inline bool gsP4FogPagesMatch(const GSDrawState& s, const GSMem::TexturePageCache& reader,
                              const uint8_t* vram) noexcept {
    const auto& c = s.context;
    const auto& tex = c.tex0;
    if (!s.prim.tme || s.prim.fst || !s.linearFilter || tex.psm != GS_PSM_T4 ||
        c.test != 0x53001u || c.clamp != 0 || s.textureWidth != 256 || s.textureHeight != 256 ||
        tex.tbw != 4 || tex.tbp0 % GSMem::BLOCKS_PER_PAGE != 0)
        return false;

    // A 256x256, aligned PSMT4 texture with TBW=4 and REPEAT/REPEAT addresses
    // four consecutive 8 KiB pages. The serial reader holds at most one
    // stale page. For each page independently, compare what the original
    // reader would expose against backing without causing a real eviction.
    constexpr auto pageSize = GSMem::TexturePageCache::kPageSize;
    const uint32_t base = tex.tbp0 / GSMem::BLOCKS_PER_PAGE;
    for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t address = ((base + i) % kGsFastPageCount) * pageSize;
        auto probe = reader;
        if (std::memcmp(probe.Resolve(vram, address), vram + address, pageSize) != 0)
            return false;
    }
    return true;
}

} // namespace drakengard
