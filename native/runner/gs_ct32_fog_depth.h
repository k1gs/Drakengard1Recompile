#pragma once

#include "gs_cpu_fastpath.h"

namespace drakengard {

// CT32 source-alpha blending with fog and a writable Z16S GEQUAL target.
// Coordinates have already passed the triangle scissor and coverage tests.
class GsCt32FogDepth {
public:
    static bool supports(const GSDrawState& state) noexcept {
        const auto& ctx = state.context;
        return state.prim.fge && state.prim.abe && !state.pabe && (ctx.alpha & 0xffu) == 0x44u &&
               ctx.frame.psm == GS_PSM_CT32 && ctx.frame.fbmsk == 0 && !(ctx.fba & 1u) &&
               ctx.zbuf.psm == GS_PSM_Z16S && !ctx.zbuf.zmask && ((ctx.test >> 14) & 1u) == 0 &&
               ((ctx.test >> 16) & 7u) == 5 && ctx.scissor.x0 <= ctx.scissor.x1 && ctx.scissor.y0 <= ctx.scissor.y1;
    }

    template<class Classify>
    GsCt32FogDepth(const GSDrawState& state, Classify&& classify) noexcept
        : frameBase(GSInternal::framePageBaseToBlock(state.context.frame.fbp)),
          depthBase(GSInternal::framePageBaseToBlock(state.context.zbuf.zbp)),
          width(std::max(state.context.frame.fbw, 1u)), fogR(state.fogR), fogG(state.fogG), fogB(state.fogB),
          clampColor((state.colclamp & 1u) != 0) {
        for (unsigned alpha = 0; alpha < actions.size(); ++alpha) {
            const auto mask = classify(uint8_t(alpha));
            // Blending with zero source alpha leaves destination RGB intact.
            actions[alpha] = (mask.writeRgb && alpha ? Rgb : 0) | (mask.writeAlpha ? Alpha : 0) |
                             (mask.writeDepth ? Depth : 0);
        }
    }

    void write(uint8_t* vram, unsigned x, unsigned y, uint32_t z, uint8_t r, uint8_t g,
               uint8_t b, uint8_t a, uint8_t fog) const noexcept {
        const unsigned action = actions[a];
        if (!action) return;
        auto* depth = vram + fastAddressByteZ16(true, depthBase, width, x, y);
        uint16_t stored;
        std::memcpy(&stored, depth, sizeof(stored));
        if (z < stored) return;
        if (action & (Rgb | Alpha)) {
            auto* pixel = vram + fastAddressByteC32(frameBase, width, x, y);
            if (action & Rgb) {
                const uint8_t alpha = (action & Alpha) ? a : pixel[3];
                const auto applyFog = [fog](unsigned channel, unsigned fogColor) {
                    return uint8_t(((fog * channel) >> 8) + (((255u - fog) * fogColor) >> 8));
                };
                blendGsCt32SourceAlpha(pixel, applyFog(r, fogR), applyFog(g, fogG), applyFog(b, fogB), a, clampColor);
                pixel[3] = alpha;
            } else {
                pixel[3] = a;
            }
        }
        if (action & Depth) {
            const auto packed = uint16_t(z);
            std::memcpy(depth, &packed, sizeof(packed));
        }
    }

private:
    enum : unsigned { Rgb = 1, Alpha = 2, Depth = 4 };
    uint32_t frameBase, depthBase, width;
    uint8_t fogR, fogG, fogB;
    bool clampColor;
    std::array<uint8_t, 256> actions;
};
}
