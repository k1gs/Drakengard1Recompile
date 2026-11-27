#pragma once

#include "runtime/gs/gs_types.h"

namespace drakengard {

inline bool gsReplayAaLine(const GSPrimitiveBatch& batch) {
    const auto& p = batch.state.prim;
    return p.aa1 && batch.vertexCount == 2 && (p.type == GS_PRIM_LINE || p.type == GS_PRIM_LINESTRIP);
}

// The CPU triangle rasterizer returns before interpolation when its rounded
// maximum plus one is below SCISSOR, or its rounded minimum minus one is
// above. The GL draw rectangle and the CPU sprite endpoints lie inside that
// envelope at every internal scale. Keep the entire one-pixel boundary band.
inline bool gsReplayOutsideScissor(const GSPrimitiveBatch& batch) {
    const auto& state = batch.state;
    const bool triangle = state.prim.type >= GS_PRIM_TRIANGLE && state.prim.type <= GS_PRIM_TRIFAN;
    const bool aaLine = gsReplayAaLine(batch);
    if (!aaLine && (state.prim.aa1 || !((triangle && batch.vertexCount == 3) ||
                                       (state.prim.type == GS_PRIM_SPRITE && batch.vertexCount == 2)))) return false;
    const auto& sc = state.context.scissor;
    if (sc.x0 > sc.x1 || sc.y0 > sc.y1) return false;
    // GSVertex holds unsigned XYZ 12.4 divided by 16. The CPU rasterizer
    // subtracts integer XYOFFSET. GS AA1 retains the full offset.
    const int ox = int(state.context.xyoffset.ofx & 0xfff0u);
    const int oy = int(state.context.xyoffset.ofy & 0xfff0u);
    // Bresenham stays between both rounded CPU endpoints. An AA1 line
    // can add one minor-axis pixel, at most half a pixel at a rounded
    // endpoint, and at most half a pixel for a scaled sampling phase.
    // Reserve three pixels, measured against both XYOFFSET conventions.
    const int guard = aaLine ? 3 : 2;
    const int highOx = aaLine ? int(state.context.xyoffset.ofx) : ox;
    const int highOy = aaLine ? int(state.context.xyoffset.ofy) : oy;
    const int left = ox + (int(sc.x0) - guard) * 16, right = highOx + (int(sc.x1) + guard) * 16;
    const int top = oy + (int(sc.y0) - guard) * 16, bottom = highOy + (int(sc.y1) + guard) * 16;
    unsigned common = 15;
    for (unsigned i = 0; i < batch.vertexCount; ++i) {
        const auto& v = batch.vertices[i];
        const float x = v.x * 16.0f, y = v.y * 16.0f;
        if (!(x >= 0 && x <= 65535 && y >= 0 && y <= 65535) || int(x) != x || int(y) != y) return false;
        common &= unsigned(x <= left) | (unsigned(x >= right) << 1) |
                  (unsigned(y <= top) << 2) | (unsigned(y >= bottom) << 3);
        if (!common) return false;
    }
    return common != 0;
}
}
