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
    const bool normalizeOddField =
        ctx.frame.fbp == 0u && ctx.frame.fbw == 10u &&
        tex.tbp0 == 80u * 32u && tex.tbw == 10u &&
        rows.length == 256 && v0.v == 24 && v1.v == 24 + 480 * 16;
    const float sourceTop = normalizeOddField ? 0.0f : float(v0.v >> 4);
    const float sourceHeight = normalizeOddField ? 480.0f : (float(v1.v >> 4) - sourceTop);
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

// Fast general CT32/CT24 sprite path for scaled/clamped/modulated/blended sprites
// (including fbw < 8 auxiliary bloom/blur/downsample targets).
inline bool drawGsCt32GeneralSprite(const GSPrimitiveBatch& batch, GsSpriteSpan columns, GsSpriteSpan rows,
                                    uint8_t* vram, GSMem::TexturePageCache& cache) noexcept {
    const auto& state = batch.state;
    const auto& ctx = state.context;
    const auto& tex = ctx.tex0;
    const auto& v0 = batch.vertices[0];
    const auto& v1 = batch.vertices[1];
    if (batch.vertexCount != 2 || state.prim.type != GS_PRIM_SPRITE || !state.prim.tme || !state.prim.fst ||
        (tex.psm != GS_PSM_CT32 && tex.psm != GS_PSM_CT24) || tex.tfx > 1u ||
        (ctx.clamp & 0xAu) != 0u ||
        !std::has_single_bit(state.textureWidth) || !std::has_single_bit(state.textureHeight) ||
        ctx.frame.psm != GS_PSM_CT32 || ctx.frame.fbmsk != 0u || (ctx.fba & 1u) != 0u || !ctx.zbuf.zmask ||
        ctx.test != (3u << 16) || ctx.scissor.x0 > ctx.scissor.x1 || ctx.scissor.y0 > ctx.scissor.y1 ||
        state.prim.fge || state.pabe || (state.scanmsk & 3u) != 0u) return false;

    const unsigned texW = state.textureWidth, texH = state.textureHeight;
    const unsigned maskX = texW - 1u, maskY = texH - 1u;
    const bool clampS = (ctx.clamp & 1u) != 0u;
    const bool clampT = (ctx.clamp & 4u) != 0u;
    const bool isCt24 = tex.psm == GS_PSM_CT24;
    const bool modulate = tex.tfx == 0u;
    const bool tcc = tex.tcc != 0u;
    const bool linear = state.linearFilter;
    const bool abe = state.prim.abe;
    const bool clampColor = (state.colclamp & 1u) != 0u;
    const uint8_t vr = v1.r, vg = v1.g, vb = v1.b, va = v1.a;
    const uint8_t ta0 = state.texa.ta0;
    const bool aem = state.texa.aem;
    const uint8_t alphaMode = static_cast<uint8_t>(ctx.alpha & 0xFFu);
    const uint8_t asel = alphaMode & 3u;
    const uint8_t bsel = (alphaMode >> 2u) & 3u;
    const uint8_t csel = (alphaMode >> 4u) & 3u;
    const uint8_t dsel = (alphaMode >> 6u) & 3u;
    const uint8_t fix = static_cast<uint8_t>((ctx.alpha >> 32u) & 0xFFu);

    const unsigned frameBase = GSInternal::framePageBaseToBlock(ctx.frame.fbp);
    const unsigned frameWidth = std::max(ctx.frame.fbw, 1u);
    const float u0f = float(v0.u >> 4), v0f = float(v0.v >> 4);
    const float uSpan = float(v1.u >> 4) - u0f, vSpan = float(v1.v >> 4) - v0f;
    const float invW = 1.0f / float(std::max(1, columns.length));
    const float invH = 1.0f / float(std::max(1, rows.length));

    const auto wrapCoord = [](int coord, unsigned mask, bool doClamp) noexcept -> unsigned {
        if (doClamp) return unsigned(std::clamp(coord, 0, int(mask)));
        return unsigned(coord) & mask;
    };
    constexpr unsigned pageMask = GSMem::TexturePageCache::kPageSize - 1u;
    const bool pageAlignedTbp = (tex.tbp0 & 31u) == 0u;
    const auto applyCt24 = [&](uint32_t val) noexcept -> uint32_t {
        if (!isCt24) return val;
        const uint32_t rgb = val & 0x00FFFFFFu;
        const uint32_t alpha = (aem && rgb == 0u) ? 0u : uint32_t(ta0);
        return rgb | (alpha << 24u);
    };
    const auto readWord = [](const uint8_t* ptr) noexcept -> uint32_t {
        uint32_t val;
        std::memcpy(&val, ptr, sizeof(val));
        return val;
    };
    const auto readTexel = [&](unsigned x, unsigned y) noexcept -> uint32_t {
        return applyCt24(readWord(cache.Resolve(vram, fastAddressByteC32(tex.tbp0, tex.tbw, x, y))));
    };
    const auto clampU8 = [](int v) noexcept -> uint8_t {
        return v < 0 ? 0u : (v > 255 ? 255u : static_cast<uint8_t>(v));
    };

    for (int y = rows.first; y <= rows.last; ++y) {
        const float ty = (float(y - rows.origin) + 0.5f) * invH;
        const int fixedV = std::clamp(int((v0f + vSpan * ty) * 16.0f + 0.5f), 0, 65535);
        const int biasedV = fixedV - 8;
        const unsigned fy = unsigned(biasedV) & 15u;
        const unsigned y0 = linear ? wrapCoord(biasedV >> 4, maskY, clampT)
                                   : wrapCoord(fixedV >> 4, maskY, clampT);
        const unsigned y1 = linear ? wrapCoord((biasedV >> 4) + 1, maskY, clampT) : y0;
        const bool sameRowPage = pageAlignedTbp && ((y0 >> 5u) == (y1 >> 5u));

        for (int x = columns.first; x <= columns.last; ++x) {
            const float tx = (float(x - columns.origin) + 0.5f) * invW;
            const int fixedU = std::clamp(int((u0f + uSpan * tx) * 16.0f + 0.5f), 0, 65535);
            uint32_t texel;
            if (linear) {
                const int biasedU = fixedU - 8;
                const unsigned fx = unsigned(biasedU) & 15u;
                const unsigned x0 = wrapCoord(biasedU >> 4, maskX, clampS);
                const unsigned x1 = wrapCoord((biasedU >> 4) + 1, maskX, clampS);
                uint32_t t00, t10, t01, t11;
                if (sameRowPage && (x0 >> 6u) == (x1 >> 6u)) {
                    const uint32_t a00 = fastAddressByteC32(tex.tbp0, tex.tbw, x0, y0);
                    const uint8_t* page = cache.Resolve(vram, a00 & ~pageMask);
                    t00 = applyCt24(readWord(page + (a00 & pageMask)));
                    t10 = applyCt24(readWord(page + (fastAddressByteC32(tex.tbp0, tex.tbw, x1, y0) & pageMask)));
                    t01 = applyCt24(readWord(page + (fastAddressByteC32(tex.tbp0, tex.tbw, x0, y1) & pageMask)));
                    t11 = applyCt24(readWord(page + (fastAddressByteC32(tex.tbp0, tex.tbw, x1, y1) & pageMask)));
                } else {
                    t00 = readTexel(x0, y0);
                    t10 = readTexel(x1, y0);
                    t01 = readTexel(x0, y1);
                    t11 = readTexel(x1, y1);
                }
                texel = filterGsBilinearUv4(t00, t10, t01, t11, fx, fy);
            } else {
                texel = readTexel(wrapCoord(fixedU >> 4, maskX, clampS), y0);
            }

            uint8_t r = static_cast<uint8_t>(texel & 0xFFu);
            uint8_t g = static_cast<uint8_t>((texel >> 8u) & 0xFFu);
            uint8_t b = static_cast<uint8_t>((texel >> 16u) & 0xFFu);
            uint8_t a = tcc ? static_cast<uint8_t>((texel >> 24u) & 0xFFu) : va;
            if (modulate) {
                r = clampU8((int(r) * int(vr)) >> 7);
                g = clampU8((int(g) * int(vg)) >> 7);
                b = clampU8((int(b) * int(vb)) >> 7);
                if (tcc) a = clampU8((int(a) * int(va)) >> 7);
            }

            uint8_t* dst = vram + fastAddressByteC32(frameBase, frameWidth, unsigned(x), unsigned(y));
            if (!abe) {
                const uint32_t packed = uint32_t(r) | (uint32_t(g) << 8u) | (uint32_t(b) << 16u) | (uint32_t(a) << 24u);
                std::memcpy(dst, &packed, sizeof(packed));
            } else if (alphaMode == 0x44u) {
                blendGsCt32SourceAlpha(dst, r, g, b, a, clampColor);
                dst[3] = a;
            } else {
                const int dr = dst[0], dg = dst[1], db = dst[2], da = dst[3];
                const int ar = asel == 0 ? int(r) : (asel == 1 ? dr : 0);
                const int ag = asel == 0 ? int(g) : (asel == 1 ? dg : 0);
                const int ab = asel == 0 ? int(b) : (asel == 1 ? db : 0);
                const int br = bsel == 0 ? int(r) : (bsel == 1 ? dr : 0);
                const int bg = bsel == 0 ? int(g) : (bsel == 1 ? dg : 0);
                const int bb = bsel == 0 ? int(b) : (bsel == 1 ? db : 0);
                const int c = csel == 0 ? int(a) : (csel == 1 ? da : int(fix));
                const int xr = dsel == 0 ? int(r) : (dsel == 1 ? dr : 0);
                const int xg = dsel == 0 ? int(g) : (dsel == 1 ? dg : 0);
                const int xb = dsel == 0 ? int(b) : (dsel == 1 ? db : 0);
                const int or_ = (((ar - br) * c) >> 7) + xr;
                const int og_ = (((ag - bg) * c) >> 7) + xg;
                const int ob_ = (((ab - bb) * c) >> 7) + xb;
                dst[0] = clampColor ? clampU8(or_) : static_cast<uint8_t>(or_ & 0xFF);
                dst[1] = clampColor ? clampU8(og_) : static_cast<uint8_t>(og_ & 0xFF);
                dst[2] = clampColor ? clampU8(ob_) : static_cast<uint8_t>(ob_ & 0xFF);
                dst[3] = a;
            }
        }
    }
    return true;
}
}
