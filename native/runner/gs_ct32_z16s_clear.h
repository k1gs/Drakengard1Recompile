#pragma once

#include "gs_cpu_fastpath.h"

namespace drakengard {

// The backing supplied to the CPU backend is a byte array and may be unaligned.
inline void fillGsClearWords(uint8_t* dst, size_t bytes, uint32_t word) noexcept {
    if (word == uint32_t(uint8_t(word)) * 0x01010101u) {
        std::memset(dst, uint8_t(word), bytes);
    } else {
        for (size_t at = 0; at < bytes; at += sizeof(word))
            std::memcpy(dst + at, &word, sizeof(word));
    }
}

// The caller supplies the exact inclusive bounds already clipped by DrawSprite.
inline bool drawGsCt32Z16sClear(const GSPrimitiveBatch& batch, int left, int top, int right, int bottom,
                                uint32_t color, uint32_t z, uint8_t* vram) noexcept {
    const auto& state = batch.state;
    const auto& ctx = state.context;
    if (batch.vertexCount != 2 || state.prim.type != GS_PRIM_SPRITE || state.prim.tme || state.prim.abe ||
        state.prim.fge || state.prim.aa1 || state.prim.iip || (state.scanmsk & 3u) ||
        ctx.frame.psm != GS_PSM_CT32 || ctx.frame.fbmsk || (ctx.fba & 1u) ||
        ctx.zbuf.psm != GS_PSM_Z16S || ctx.zbuf.zmask || ctx.test != (3u << 16) ||
        ctx.scissor.x0 > ctx.scissor.x1 || ctx.scissor.y0 > ctx.scissor.y1) return false;

    const uint32_t stride = ctx.frame.fbw;
    if (left != 0 || right < 63 || right > 2047 || (right & 63) != 63 ||
        stride != uint32_t(right + 1) / 64 || top < 0 || (top & 63) ||
        bottom < top || bottom > 2047 || (bottom & 31) != 31) return false;

    constexpr uint32_t pageBytes = GSMem::GS_PAGE_SIZE;
    constexpr uint32_t blockBytes = pageBytes / GSMem::BLOCKS_PER_PAGE;
    constexpr uint32_t pages = GSMem::MEMORY_SIZE / pageBytes;
    if (ctx.frame.fbp >= pages || ctx.zbuf.zbp >= pages) return false;
    const uint32_t colorFirst = ctx.frame.fbp + uint32_t(top / 32) * stride;
    const uint32_t colorEnd = ctx.frame.fbp + uint32_t((bottom + 1) / 32) * stride;
    const uint32_t depthFirst = ctx.zbuf.zbp + uint32_t(top / 64) * stride;
    const uint32_t depthFullEnd = ctx.zbuf.zbp + uint32_t((bottom + 1) / 64) * stride;
    const uint32_t depthEnd = depthFullEnd + ((bottom & 63) == 31 ? stride : 0u);
    // Disjoint physical spans allow all color writes to precede all depth writes.
    if (colorEnd > pages || depthEnd > pages || (colorFirst < depthEnd && depthFirst < colorEnd))
        return false;

    fillGsClearWords(vram + colorFirst * pageBytes, (colorEnd - colorFirst) * pageBytes, color);
    const uint32_t depthPair = uint32_t(uint16_t(z)) * 0x00010001u;
    fillGsClearWords(vram + depthFirst * pageBytes, (depthFullEnd - depthFirst) * pageBytes, depthPair);
    // A final 32-line Z16S strip occupies 16 swizzled 16x8 blocks in each page.
    for (uint32_t page = depthFullEnd; page < depthEnd; ++page) {
        for (unsigned y = 0; y < 4; ++y) {
            for (auto block : kGsBlockTableZ16S[y])
                fillGsClearWords(vram + page * pageBytes + block * blockBytes, blockBytes, depthPair);
        }
    }
    return true;
}

} // namespace drakengard
