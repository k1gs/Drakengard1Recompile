#pragma once

#include "gs_ct32_decal_sprite.h"

namespace drakengard {

// The sprite has already been clipped. The two ALPHA equations use source alpha,
// write all four CT32 channels and have no other framebuffer or depth effects.
inline bool supportsGsP8SpriteCt32(const GSDrawState& state) noexcept {
    const auto& ctx = state.context;
    const uint8_t mode = uint8_t(ctx.alpha);
    return ctx.frame.psm == GS_PSM_CT32 && !ctx.frame.fbmsk && !(ctx.fba & 1u) &&
           ctx.zbuf.zmask && ctx.test == (3u << 16) && state.prim.abe && !state.prim.fge &&
           !state.pabe && !(state.scanmsk & 3u) && (mode == 0x41u || mode == 0x88u);
}

inline void blendGsP8SpriteCt32(uint8_t* pixel, uint8_t r, uint8_t g, uint8_t b, uint8_t a,
                                uint8_t mode, bool clampColor) noexcept {
    if (mode == 0x88u) {
        // (Cs - 0) * As / 128 + 0
        pixel[0] = packGsBlendChannel((int(r) * a) >> 7, clampColor);
        pixel[1] = packGsBlendChannel((int(g) * a) >> 7, clampColor);
        pixel[2] = packGsBlendChannel((int(b) * a) >> 7, clampColor);
    } else {
        // (Cd - Cs) * As / 128 + Cd
        const auto channel = [a, clampColor](int src, int dst) {
            return packGsBlendChannel((((dst - src) * a) >> 7) + dst, clampColor);
        };
        pixel[0] = channel(r, pixel[0]);
        pixel[1] = channel(g, pixel[1]);
        pixel[2] = channel(b, pixel[2]);
    }
    pixel[3] = a;
}

// A 64x64 PSMT8 image at a page-aligned TBP is wholly inside one GS texture page.
// Keep the value returned by the real cache, including stale data, for the whole draw.
template<class EmitPixel>
bool drawGsP8PageSprite(const GSPrimitiveBatch& batch, GsSpriteSpan columns, GsSpriteSpan rows,
                        const GsFastClut& clut, const uint8_t* vram, GSMem::TexturePageCache& cache,
                        EmitPixel emit) {
    const auto& state = batch.state;
    const auto& ctx = state.context;
    const auto& tex = ctx.tex0;
    if (batch.vertexCount != 2 || state.prim.type != GS_PRIM_SPRITE || !state.prim.tme || !state.prim.fst ||
        !clut.valid || !state.linearFilter || tex.psm != GS_PSM_T8 || (tex.tbp0 & 31u) ||
        state.textureWidth != 64 || state.textureHeight != 64 || (ctx.clamp & 15u) ||
        !supportsGsP8SpriteCt32(state)) return false;

    const int width = columns.last - columns.first + 1, height = rows.last - rows.first + 1;
    if (width < 1 || width > 2048 || height < 1 || int64_t(width) * height < 4096) return false;
    const auto sourcePages = computeGsTexturePages(tex.psm, tex.tbp0, tex.tbw, 64, 64);
    if (sourcePages.intersects(computeGsDrawWrittenPages(batch))) return false;

    struct Taps { uint8_t first, second, weight; };
    const auto axis = [](GsSpriteSpan span, int coordinate, uint16_t firstUV, uint16_t lastUV) {
        const float start = float(firstUV >> 4);
        const float fraction = (float(coordinate - span.origin) + 0.5f) / float(span.length);
        const float value = start + (float(lastUV >> 4) - start) * fraction;
        const int fixed = std::clamp(int(value * 16.0f + 0.5f), 0, 65535) - 8;
        const auto low = unsigned(fixed >> 4);
        return Taps{uint8_t(low & 63u), uint8_t((low + 1u) & 63u), uint8_t(unsigned(fixed) & 15u)};
    };
    const auto& first = batch.vertices[0];
    const auto& last = batch.vertices[1];
    std::array<Taps, 2048> horizontal;
    for (int x = 0; x < width; ++x)
        horizontal[x] = axis(columns, columns.first + x, first.u, last.u);

    constexpr uint32_t pageMask = GSMem::TexturePageCache::kPageSize - 1u;
    const uint8_t* page = cache.Resolve(vram, fastAddressByteP8(tex.tbp0, tex.tbw, 0, 0) & ~pageMask);
    std::array<std::array<uint32_t, 64>, 64> colors;
    for (unsigned y = 0; y < 64; ++y)
        for (unsigned x = 0; x < 64; ++x)
            colors[y][x] = clut.entries[page[kGsPageOffsetsP8[y][x]]];

    for (int y = rows.first; y <= rows.last; ++y) {
        const auto v = axis(rows, y, first.v, last.v);
        const auto& upper = colors[v.first];
        const auto& lower = colors[v.second];
        for (int x = 0; x < width; ++x) {
            const auto u = horizontal[x];
            const auto rgba = filterGsBilinearUv4(upper[u.first], upper[u.second], lower[u.first], lower[u.second],
                                                 u.weight, v.weight);
            emit(columns.first + x, y, rgba);
        }
    }
    return true;
}

} // namespace drakengard
