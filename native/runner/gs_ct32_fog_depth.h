#pragma once

#include "gs_cpu_fastpath.h"

namespace drakengard {

// CT32 opaque or source-alpha blended, optional fog, writable Z16S or Z24 GEQUAL target.
// Coordinates have already passed the triangle scissor and coverage tests.
class GsCt32FogDepth {
public:
    static bool supports(const GSDrawState& state) noexcept {
        const auto& ctx = state.context;
        const bool z16s = ctx.zbuf.psm == GS_PSM_Z16S;
        const bool z24 = ctx.zbuf.psm == GS_PSM_Z24;
        const bool okBlend = !state.prim.abe || ((ctx.alpha & 0xffu) == 0x44u && !state.pabe);
        return okBlend &&
               ctx.frame.psm == GS_PSM_CT32 && ctx.frame.fbmsk == 0 && !(ctx.fba & 1u) &&
               (z16s || z24) && !ctx.zbuf.zmask && ((ctx.test >> 14) & 1u) == 0 &&
               ((ctx.test >> 16) & 7u) == 5 && ctx.scissor.x0 <= ctx.scissor.x1 && ctx.scissor.y0 <= ctx.scissor.y1;
    }

    template<class Classify>
    GsCt32FogDepth(const GSDrawState& state, Classify&& classify) noexcept
        : frameBase(GSInternal::framePageBaseToBlock(state.context.frame.fbp)),
          depthBase(GSInternal::framePageBaseToBlock(state.context.zbuf.zbp)),
          width(std::max(state.context.frame.fbw, 1u)), fogR(state.fogR), fogG(state.fogG), fogB(state.fogB),
          clampColor((state.colclamp & 1u) != 0),
          useFog(state.prim.fge),
          useBlend(state.prim.abe),
          isZ24(state.context.zbuf.psm == GS_PSM_Z24) {
        for (unsigned alpha = 0; alpha < actions.size(); ++alpha) {
            const auto mask = classify(uint8_t(alpha));
            // Blending with zero source alpha leaves destination RGB intact.
            const bool writeRgb = mask.writeRgb && (!useBlend || alpha != 0u);
            actions[alpha] = (writeRgb ? Rgb : 0) | (mask.writeAlpha ? Alpha : 0) |
                             (mask.writeDepth ? Depth : 0);
        }
    }

    void write(uint8_t* vram, unsigned x, unsigned y, uint32_t z, uint8_t r, uint8_t g,
               uint8_t b, uint8_t a, uint8_t fog) const noexcept {
        const unsigned action = actions[a];
        if (!action) return;
        uint8_t* depth;
        uint32_t oldZWord = 0u;
        if (isZ24) {
            depth = vram + fastAddressByteZ32(depthBase, width, x, y);
            std::memcpy(&oldZWord, depth, sizeof(oldZWord));
            if (z < (oldZWord & 0x00FFFFFFu)) return;
        } else {
            depth = vram + fastAddressByteZ16(true, depthBase, width, x, y);
            uint16_t stored;
            std::memcpy(&stored, depth, sizeof(stored));
            if (z < stored) return;
        }
        if (action & (Rgb | Alpha)) {
            auto* pixel = vram + fastAddressByteC32(frameBase, width, x, y);
            if (action & Rgb) {
                uint8_t sr = r, sg = g, sb = b;
                if (useFog) {
                    const uint32_t invFog = 255u - fog;
                    sr = uint8_t(((fog * sr) >> 8) + ((invFog * fogR) >> 8));
                    sg = uint8_t(((fog * sg) >> 8) + ((invFog * fogG) >> 8));
                    sb = uint8_t(((fog * sb) >> 8) + ((invFog * fogB) >> 8));
                }
                const uint8_t alpha = (action & Alpha) ? a : pixel[3];
                if (useBlend) {
                    blendGsCt32SourceAlpha(pixel, sr, sg, sb, a, clampColor);
                    pixel[3] = alpha;
                } else {
                    const uint32_t packed = uint32_t(sr) | (uint32_t(sg) << 8u) |
                                            (uint32_t(sb) << 16u) | (uint32_t(alpha) << 24u);
                    std::memcpy(pixel, &packed, sizeof(packed));
                }
            } else {
                pixel[3] = a;
            }
        }
        if (action & Depth) {
            if (isZ24) {
                const uint32_t merged = (oldZWord & 0xFF000000u) | (z & 0x00FFFFFFu);
                std::memcpy(depth, &merged, sizeof(merged));
            } else {
                const auto packed = uint16_t(z);
                std::memcpy(depth, &packed, sizeof(packed));
            }
        }
    }

private:
    enum : unsigned { Rgb = 1, Alpha = 2, Depth = 4 };
    uint32_t frameBase, depthBase, width;
    uint8_t fogR, fogG, fogB;
    bool clampColor, useFog, useBlend, isZ24;
    std::array<uint8_t, 256> actions;
};
}
