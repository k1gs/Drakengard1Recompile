#pragma once

#include "gs_cpu_fastpath.h"

namespace drakengard {
struct GsSpriteSpan {
    int origin, length, first, last;
};

// The unclipped rectangle advances one source texel per destination column.
// For a power-of-two width the scalar sprite's division and multiplication are
// exact, giving the center of that texel and zero horizontal filter weight.
inline bool drawGsCt32DecalSprite(const GSPrimitiveBatch& batch, GsSpriteSpan columns, GsSpriteSpan rows,
                                 uint8_t* vram, GSMem::TexturePageCache& cache) noexcept {
    const auto& state = batch.state;
    const auto& ctx = state.context;
    const auto& tex = ctx.tex0;
    const auto& v0 = batch.vertices[0];
    const auto& v1 = batch.vertices[1];
    const int sourceX = v0.u >> 4;
    if (batch.vertexCount != 2 || state.prim.type != GS_PRIM_SPRITE || !state.prim.tme || !state.prim.fst ||
        !state.linearFilter || tex.psm != GS_PSM_CT32 || tex.tfx != 1 ||
        (ctx.clamp & 15u) || !std::has_single_bit(state.textureWidth) || !std::has_single_bit(state.textureHeight) ||
        !std::has_single_bit(static_cast<unsigned>(columns.length)) || (v1.u >> 4) - sourceX != columns.length ||
        ctx.frame.psm != GS_PSM_CT32 || ctx.frame.fbmsk || (ctx.fba & 1u) || !ctx.zbuf.zmask ||
        ctx.test != (3u << 16) || ctx.scissor.x0 > ctx.scissor.x1 || ctx.scissor.y0 > ctx.scissor.y1 ||
        state.prim.fge || state.pabe || (state.scanmsk & 3u) ||
        (state.prim.abe && ((ctx.alpha & 255u) != 0x64u || ((ctx.alpha >> 32) & 255u) != 64u))) return false;

    const unsigned maskX = state.textureWidth - 1, maskY = state.textureHeight - 1;
    const unsigned frameBase = GSInternal::framePageBaseToBlock(ctx.frame.fbp);
    const unsigned frameWidth = std::max(ctx.frame.fbw, 1u);
    const float sourceTop = float(v0.v >> 4), sourceHeight = float(v1.v >> 4) - sourceTop;
    constexpr unsigned pageMask = GSMem::TexturePageCache::kPageSize - 1;
    const uint32_t vertexAlpha = uint32_t(v1.a) << 24;
    const auto read = [](const uint8_t* pointer) {
        uint32_t value;
        std::memcpy(&value, pointer, sizeof(value));
        return value;
    };

    for (int y = rows.first; y <= rows.last; ++y) {
        // Match DrawSprite's FST endpoint truncation and rounding before the
        // sampler applies the signed half-texel bias.
        const float ty = (float(y - rows.origin) + 0.5f) / float(rows.length);
        const float texV = sourceTop + sourceHeight * ty;
        const int biased = std::clamp(int(texV * 16.0f + 0.5f), 0, 65535) - 8;
        const unsigned weight = unsigned(biased) & 15u;
        const unsigned y0 = unsigned(biased >> 4) & maskY, y1 = unsigned((biased >> 4) + 1) & maskY;
        for (int x = columns.first; x <= columns.last; ++x) {
            const unsigned x0 = unsigned(sourceX + (x - columns.origin)) & maskX;
            const unsigned x1 = (x0 + 1) & maskX;
            const auto top = fastAddressByteC32(tex.tbp0, tex.tbw, x0, y0);
            const auto bottom = fastAddressByteC32(tex.tbp0, tex.tbw, x0, y1);
            uint32_t a, b;
            if ((tex.tbp0 & 31u) == 0 && (x0 >> 6) == (x1 >> 6) && (y0 >> 5) == (y1 >> 5)) {
                const auto* page = cache.Resolve(vram, top & ~pageMask);
                a = read(page + (top & pageMask));
                b = read(page + (bottom & pageMask));
            } else {
                // Zero-weight right taps still change the one-page GS cache.
                // Resolve in raster order before a potentially aliased FB write.
                a = read(cache.Resolve(vram, top));
                cache.Resolve(vram, fastAddressByteC32(tex.tbp0, tex.tbw, x1, y0));
                b = read(cache.Resolve(vram, bottom));
                cache.Resolve(vram, fastAddressByteC32(tex.tbp0, tex.tbw, x1, y1));
            }
            uint32_t color = filterGsBilinearUv4(a, a, b, b, 0, weight);
            if (!tex.tcc) color = (color & 0x00ffffffu) | vertexAlpha;
            auto* destination = vram + fastAddressByteC32(frameBase, frameWidth, x, y);
            if (state.prim.abe) {
                const uint32_t previous = read(destination);
                // (Cs-Cd)*64/128+Cd is the floor of the average in each channel.
                const uint32_t average = (color & previous) + (((color ^ previous) & 0xfefefefeu) >> 1);
                color = (average & 0x00ffffffu) | (color & 0xff000000u);
            }
            std::memcpy(destination, &color, sizeof(color));
        }
    }
    return true;
}
}
