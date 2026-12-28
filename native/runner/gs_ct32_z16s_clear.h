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
    const bool noopTest = ctx.test == (3u << 16) ||
                          (ctx.zbuf.zmask && (ctx.test == 0u || ctx.test == ((3u << 16) | 3u)));
    if (batch.vertexCount != 2 || state.prim.type != GS_PRIM_SPRITE || state.prim.tme ||
        state.prim.fge || state.prim.aa1 || (state.scanmsk & 3u) ||
        ctx.frame.psm != GS_PSM_CT32 || (ctx.fba & 1u) ||
        !noopTest ||
        ctx.scissor.x0 > ctx.scissor.x1 || ctx.scissor.y0 > ctx.scissor.y1) return false;

    const uint32_t stride = std::max<uint32_t>(ctx.frame.fbw, 1u);
    constexpr uint32_t pageBytes = GSMem::GS_PAGE_SIZE;
    constexpr uint32_t blockBytes = pageBytes / GSMem::BLOCKS_PER_PAGE;
    constexpr uint32_t pages = GSMem::MEMORY_SIZE / pageBytes;
    if (ctx.frame.fbp >= pages) return false;

    // Fast path 1: CT32 color-only sprite (zmask != 0), opaque or alpha-blended, with optional fbmsk
    if (ctx.zbuf.zmask) {
        const uint32_t fbmsk = ctx.frame.fbmsk;
        if (!state.prim.abe && fbmsk == 0u &&
            left == 0 && right >= 63 && right <= 2047 && (right & 63) == 63 &&
            stride == uint32_t(right + 1) / 64 && top >= 0 && (top & 31) == 0 &&
            bottom >= top && bottom <= 2047 && (bottom & 31) == 31) {
            const uint32_t colorFirst = ctx.frame.fbp + uint32_t(top / 32) * stride;
            const uint32_t colorEnd = ctx.frame.fbp + uint32_t((bottom + 1) / 32) * stride;
            if (colorEnd <= pages) {
                fillGsClearWords(vram + colorFirst * pageBytes, (colorEnd - colorFirst) * pageBytes, color);
                return true;
            }
        }
        const uint32_t frameBase = ctx.frame.fbp * GSMem::BLOCKS_PER_PAGE;
        if (!state.prim.abe) {
            if (fbmsk == 0u) {
                for (int y = top; y <= bottom; ++y)
                    for (int x = left; x <= right; ++x)
                        std::memcpy(vram + fastAddressByteC32(frameBase, stride, uint32_t(x), uint32_t(y)), &color, sizeof(color));
            } else {
                const uint32_t maskedSrc = color & ~fbmsk;
                for (int y = top; y <= bottom; ++y) {
                    for (int x = left; x <= right; ++x) {
                        uint8_t* dst = vram + fastAddressByteC32(frameBase, stride, uint32_t(x), uint32_t(y));
                        uint32_t old{};
                        std::memcpy(&old, dst, sizeof(old));
                        const uint32_t out = (old & fbmsk) | maskedSrc;
                        std::memcpy(dst, &out, sizeof(out));
                    }
                }
            }
            return true;
        }
        if (state.pabe) return false;
        const uint8_t sr = static_cast<uint8_t>(color & 0xFFu);
        const uint8_t sg = static_cast<uint8_t>((color >> 8u) & 0xFFu);
        const uint8_t sb = static_cast<uint8_t>((color >> 16u) & 0xFFu);
        const uint8_t sa = static_cast<uint8_t>((color >> 24u) & 0xFFu);
        const bool clampColor = (state.colclamp & 1u) != 0u;
        const uint8_t alphaMode = static_cast<uint8_t>(ctx.alpha & 0xFFu);
        if (alphaMode == 0x44u && fbmsk == 0u) {
            for (int y = top; y <= bottom; ++y) {
                for (int x = left; x <= right; ++x) {
                    uint8_t* dst = vram + fastAddressByteC32(frameBase, stride, uint32_t(x), uint32_t(y));
                    blendGsCt32SourceAlpha(dst, sr, sg, sb, sa, clampColor);
                    dst[3] = sa;
                }
            }
            return true;
        }
        const uint8_t asel = alphaMode & 3u, bsel = (alphaMode >> 2u) & 3u;
        const uint8_t csel = (alphaMode >> 4u) & 3u, dsel = (alphaMode >> 6u) & 3u;
        const uint8_t fix = static_cast<uint8_t>((ctx.alpha >> 32u) & 0xFFu);
        const auto clampU8 = [](int v) noexcept -> uint8_t {
            return v < 0 ? 0u : (v > 255 ? 255u : static_cast<uint8_t>(v));
        };
        for (int y = top; y <= bottom; ++y) {
            for (int x = left; x <= right; ++x) {
                uint8_t* dst = vram + fastAddressByteC32(frameBase, stride, uint32_t(x), uint32_t(y));
                uint32_t old{};
                std::memcpy(&old, dst, sizeof(old));
                const int dr = int(old & 0xFFu), dg = int((old >> 8u) & 0xFFu),
                          db = int((old >> 16u) & 0xFFu), da = int((old >> 24u) & 0xFFu);
                const int ar = asel == 0 ? int(sr) : (asel == 1 ? dr : 0);
                const int ag = asel == 0 ? int(sg) : (asel == 1 ? dg : 0);
                const int ab = asel == 0 ? int(sb) : (asel == 1 ? db : 0);
                const int br = bsel == 0 ? int(sr) : (bsel == 1 ? dr : 0);
                const int bg = bsel == 0 ? int(sg) : (bsel == 1 ? dg : 0);
                const int bb = bsel == 0 ? int(sb) : (bsel == 1 ? db : 0);
                const int c = csel == 0 ? int(sa) : (csel == 1 ? da : int(fix));
                const int xr = dsel == 0 ? int(sr) : (dsel == 1 ? dr : 0);
                const int xg = dsel == 0 ? int(sg) : (dsel == 1 ? dg : 0);
                const int xb = dsel == 0 ? int(sb) : (dsel == 1 ? db : 0);
                const uint32_t or_ = clampColor ? clampU8((((ar - br) * c) >> 7) + xr) : uint8_t(((((ar - br) * c) >> 7) + xr) & 0xFF);
                const uint32_t og_ = clampColor ? clampU8((((ag - bg) * c) >> 7) + xg) : uint8_t(((((ag - bg) * c) >> 7) + xg) & 0xFF);
                const uint32_t ob_ = clampColor ? clampU8((((ab - bb) * c) >> 7) + xb) : uint8_t(((((ab - bb) * c) >> 7) + xb) & 0xFF);
                const uint32_t blended = or_ | (og_ << 8u) | (ob_ << 16u) | (uint32_t(sa) << 24u);
                const uint32_t out = fbmsk ? ((old & fbmsk) | (blended & ~fbmsk)) : blended;
                std::memcpy(dst, &out, sizeof(out));
            }
        }
        return true;
    }

    if (state.prim.abe || ctx.frame.fbmsk) return false;

    // Fast path 2: CT32 + Z24 clear (preserves upper 8 bits of Z24 words)
    if (ctx.zbuf.psm == GS_PSM_Z24) {
        if (ctx.zbuf.zbp >= pages) return false;
        const uint32_t frameBase = ctx.frame.fbp * GSMem::BLOCKS_PER_PAGE;
        const uint32_t zBase = ctx.zbuf.zbp * GSMem::BLOCKS_PER_PAGE;
        const uint32_t z24 = z & 0x00FFFFFFu;
        for (int y = top; y <= bottom; ++y) {
            for (int x = left; x <= right; ++x) {
                std::memcpy(vram + fastAddressByteC32(frameBase, stride, uint32_t(x), uint32_t(y)), &color, sizeof(color));
                const uint32_t zAddr = fastAddressByteZ32(zBase, stride, uint32_t(x), uint32_t(y));
                uint32_t oldZ{};
                std::memcpy(&oldZ, vram + zAddr, sizeof(oldZ));
                const uint32_t merged = (oldZ & 0xFF000000u) | z24;
                std::memcpy(vram + zAddr, &merged, sizeof(merged));
            }
        }
        return true;
    }

    if (ctx.zbuf.psm != GS_PSM_Z16S) return false;

    if (left != 0 || right < 63 || right > 2047 || (right & 63) != 63 ||
        stride != uint32_t(right + 1) / 64 || top < 0 || (top & 63) ||
        bottom < top || bottom > 2047 || (bottom & 31) != 31) return false;

    if (ctx.zbuf.zbp >= pages) return false;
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
